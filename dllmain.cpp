#include "TcpBridge.hpp" // must come first — see note in its header

#include <Mod/CppUserModBase.hpp>
#include <DynamicOutput/DynamicOutput.hpp>
#include <UE4SSProgram.hpp>
#include <Unreal/AActor.hpp>
#include <Unreal/Hooks/Hooks.hpp>
#include <Unreal/World.hpp>
#include <Unreal/UObjectGlobals.hpp>
#include <Unreal/UObject.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>       // UClass + UFunction (v4.x location)
#include <Unreal/CoreUObject/UObject/UnrealType.hpp>  // FProperty, CastField, TFieldRange
#include <Unreal/CoreUObject/UObject/FStrProperty.hpp>
#include <Unreal/FSoftObjectPath.hpp>
#include <Unreal/Core/Containers/FString.hpp>
#include <imgui.h>

#include <atomic>
#include <mutex>
#include <future>
#include <deque>
#include <vector>
#include <memory>
#include <cstdio>

using namespace RC;
using namespace RC::Unreal;

// ============================= wide <-> utf8 =============================

static std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), len);
    return out;
}

static std::string WideToUtf8(const std::wstring& s)
{
    if (s.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), len, nullptr, nullptr);
    return out;
}

// v4.x: FString::GetCharArray() now returns the backing TArray<TCHAR>, not a
// pointer. operator*() is the new way to get a const TCHAR*.
static std::wstring FStringToWide(const FString& s)
{
    return std::wstring(*s);
}

static std::string FStringToUtf8(const FString& s)
{
    return WideToUtf8(FStringToWide(s));
}

static std::string FStringToUtf8(const RC::StringType& s)
{
    return WideToUtf8(s);
}

// ===================== UObject* <-> opaque handle string =====================
// CAVEAT: this is a raw pointer dressed as hex. Treat it as valid only within
// one short find -> get/set/call round trip, not as a long-lived ID — if the
// object is GC'd between calls, using the handle crashes the game.

static std::string ObjectToHandle(UObject* obj)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%p", (void*)obj);
    return buf;
}

static UObject* HandleToObject(const std::string& handle)
{
    void* ptr = nullptr;
    std::sscanf(handle.c_str(), "0x%p", &ptr);
    return reinterpret_cast<UObject*>(ptr);
}

// ===================== generic property read/write (scalars) =====================

static JsonValue PropertyToJson(FProperty* prop, void* container)
{
    if (auto* p = CastField<FBoolProperty>(prop))
        return JsonValue::MakeBool(p->GetPropertyValueInContainer(container));
    if (auto* p = CastField<FIntProperty>(prop))
        return JsonValue::MakeNumber(*p->ContainerPtrToValuePtr<int32_t>(container));
    if (auto* p = CastField<FFloatProperty>(prop))
        return JsonValue::MakeNumber(*p->ContainerPtrToValuePtr<float>(container));
    if (auto* p = CastField<FDoubleProperty>(prop))
        return JsonValue::MakeNumber(*p->ContainerPtrToValuePtr<double>(container));
    if (auto* p = CastField<FStrProperty>(prop))
    {
        FString* s = p->ContainerPtrToValuePtr<FString>(container);
        return JsonValue::MakeString(FStringToUtf8(*s));
    }
    if (auto* p = CastField<FNameProperty>(prop))
    {
        FName* n = p->ContainerPtrToValuePtr<FName>(container);
        return JsonValue::MakeString(FStringToUtf8(n->ToString()));
    }
    if (auto* p = CastField<FObjectProperty>(prop))
    {
        UObject** objPtr = p->ContainerPtrToValuePtr<UObject*>(container);
        return JsonValue::MakeString(ObjectToHandle(*objPtr));
    }
    throw std::runtime_error("unsupported property type: " + FStringToUtf8(prop->GetClass().GetName()));
}

static void JsonToProperty(FProperty* prop, void* container, const JsonValue& value)
{
    if (auto* p = CastField<FBoolProperty>(prop))
        { p->SetPropertyValueInContainer(container, value.AsBool()); return; }
    if (auto* p = CastField<FIntProperty>(prop))
        { *p->ContainerPtrToValuePtr<int32_t>(container) = (int32_t)value.AsNumber(); return; }
    if (auto* p = CastField<FFloatProperty>(prop))
        { *p->ContainerPtrToValuePtr<float>(container) = (float)value.AsNumber(); return; }
    if (auto* p = CastField<FDoubleProperty>(prop))
        { *p->ContainerPtrToValuePtr<double>(container) = value.AsNumber(); return; }
    if (auto* p = CastField<FStrProperty>(prop))
        { *p->ContainerPtrToValuePtr<FString>(container) = FString(Utf8ToWide(value.AsString()).c_str()); return; }
    if (auto* p = CastField<FNameProperty>(prop))
        { *p->ContainerPtrToValuePtr<FName>(container) = FName(Utf8ToWide(value.AsString()).c_str(), FNAME_Add); return; }
    if (auto* p = CastField<FObjectProperty>(prop))
        { *p->ContainerPtrToValuePtr<UObject*>(container) = HandleToObject(value.AsString()); return; }
    throw std::runtime_error("unsupported property type: " + FStringToUtf8(prop->GetClass().GetName()));
}

// ============================= command handlers =============================

static JsonValue Ok(JsonValue data = JsonValue::MakeNull())
{
    JsonValue r = JsonValue::MakeObject();
    r["ok"] = JsonValue::MakeBool(true);
    r["data"] = data;
    return r;
}

static JsonValue HandlePing(const JsonValue&)
{
    return Ok(JsonValue::MakeString("pong"));
}

static JsonValue HandleFindObject(const JsonValue& args)
{
    std::wstring path = Utf8ToWide(args["path"].AsString());
    UObject* obj = UObjectGlobals::StaticFindObject<UObject*>(nullptr, nullptr, path.c_str());
    if (!obj) throw std::runtime_error("object not found: " + args["path"].AsString());

    JsonValue data = JsonValue::MakeObject();
    data["handle"] = JsonValue::MakeString(ObjectToHandle(obj));
    data["full_name"] = JsonValue::MakeString(FStringToUtf8(obj->GetFullName()));
    return Ok(data);
}

// Mirrors UE4SSTestMod's UObjectGlobals::FindFirstOf(STR("PlayerController"))
// pattern — first live instance of a class, by short class name.
static JsonValue HandleFindFirstOf(const JsonValue& args)
{
    std::wstring className = Utf8ToWide(args["class_name"].AsString());
    UObject* obj = UObjectGlobals::FindFirstOf(className.c_str());
    if (!obj) throw std::runtime_error("no instance of class found: " + args["class_name"].AsString());

    JsonValue data = JsonValue::MakeObject();
    data["handle"] = JsonValue::MakeString(ObjectToHandle(obj));
    data["full_name"] = JsonValue::MakeString(FStringToUtf8(obj->GetFullName()));
    return Ok(data);
}

static JsonValue HandleFindAllOf(const JsonValue& args)
{
    std::wstring className = Utf8ToWide(args["class_name"].AsString());
    std::vector<UObject*> objs;
    UObjectGlobals::FindAllOf(className.c_str(), objs);

    JsonValue arr = JsonValue::MakeArray();
    for (UObject* obj : objs)
    {
        if (!obj) continue;
        JsonValue entry = JsonValue::MakeObject();
        entry["handle"] = JsonValue::MakeString(ObjectToHandle(obj));
        entry["full_name"] = JsonValue::MakeString(FStringToUtf8(obj->GetFullName()));
        arr.arrayValue.push_back(entry);
    }
    return Ok(arr);
}

static JsonValue HandleGetProperty(const JsonValue& args)
{
    UObject* obj = HandleToObject(args["object"].AsString());
    if (!obj) throw std::runtime_error("null object handle");

    std::wstring name = Utf8ToWide(args["name"].AsString());
    FProperty* prop = obj->GetPropertyByNameInChain(name.c_str());
    if (!prop) throw std::runtime_error("property not found");

    return Ok(PropertyToJson(prop, obj));
}

static JsonValue HandleSetProperty(const JsonValue& args)
{
    UObject* obj = HandleToObject(args["object"].AsString());
    if (!obj) throw std::runtime_error("null object handle");

    std::wstring name = Utf8ToWide(args["name"].AsString());
    FProperty* prop = obj->GetPropertyByNameInChain(name.c_str());
    if (!prop) throw std::runtime_error("property not found");

    JsonToProperty(prop, obj, args["value"]);
    return Ok();
}

static JsonValue HandleCallFunction(const JsonValue& args)
{
    UObject* obj = HandleToObject(args["object"].AsString());
    if (!obj) throw std::runtime_error("null object handle");

    std::wstring funcName = Utf8ToWide(args["function"].AsString());
    UFunction* func = obj->GetFunctionByName(funcName.c_str());
    if (!func) throw std::runtime_error("function not found");

    std::vector<uint8_t> buffer(func->GetPropertiesSize(), 0);

    const JsonValue& params = args["params"];
    for (FProperty* param : TFieldRange<FProperty>(func, EFieldIterationFlags::None))
    {
        std::string paramName = FStringToUtf8(param->GetName());
        if (params.HasKey(paramName))
            JsonToProperty(param, buffer.data(), params[paramName]);
    }

    obj->ProcessEvent(func, buffer.data());

    // Return every named parameter's post-call value, including out-params and,
    // by Unreal convention, "ReturnValue" if the function returns one.
    JsonValue outParams = JsonValue::MakeObject();
    for (FProperty* param : TFieldRange<FProperty>(func, EFieldIterationFlags::None))
    {
        std::string paramName = FStringToUtf8(param->GetName());
        try { outParams[paramName] = PropertyToJson(param, buffer.data()); }
        catch (...) { /* skip unsupported types instead of failing the whole call */ }
    }
    return Ok(outParams);
}

static JsonValue Dispatch(const JsonValue& request)
{
    std::string cmd = request["cmd"].AsString();
    const JsonValue& args = request["args"];

    if (cmd == "ping")          return HandlePing(args);
    if (cmd == "find_object")   return HandleFindObject(args);
    if (cmd == "find_first_of") return HandleFindFirstOf(args);
    if (cmd == "find_all_of")   return HandleFindAllOf(args);
    if (cmd == "get_property")  return HandleGetProperty(args);
    if (cmd == "set_property")  return HandleSetProperty(args);
    if (cmd == "call_function") return HandleCallFunction(args);

    throw std::runtime_error("unknown command: " + cmd);
}

// ===================== game-thread queue =====================
// TCP client threads never touch UObjects directly. They enqueue a request and
// block on a future; the actor tick hook (guaranteed to run on the game
// thread — same mechanism UE4SSTestMod used for SpawnEN000) drains the queue
// and resolves the futures.

struct PendingRequest
{
    JsonValue request;
    std::promise<JsonValue> result;
};

static std::mutex g_queueMutex;
static std::deque<std::shared_ptr<PendingRequest>> g_queue;
static std::atomic<uint64_t> g_commandsProcessed{0};

static JsonValue EnqueueAndWaitForGameThread(const JsonValue& request)
{
    auto pending = std::make_shared<PendingRequest>();
    pending->request = request;
    std::future<JsonValue> future = pending->result.get_future();
    {
        std::lock_guard<std::mutex> lock(g_queueMutex);
        g_queue.push_back(pending);
    }
    return future.get(); // blocks this TCP client thread only, never the game thread
}

static void DrainQueueOnGameThread()
{
    std::deque<std::shared_ptr<PendingRequest>> batch;
    {
        std::lock_guard<std::mutex> lock(g_queueMutex);
        if (g_queue.empty()) return;
        batch.swap(g_queue);
    }
    for (auto& pending : batch)
    {
        JsonValue response;
        try { response = Dispatch(pending->request); }
        catch (const std::exception& e)
        {
            response = JsonValue::MakeObject();
            response["ok"] = JsonValue::MakeBool(false);
            response["error"] = JsonValue::MakeString(e.what());
        }
        pending->result.set_value(response);
        ++g_commandsProcessed;
    }
}

// ============================= the mod =============================

class PyBridgeMod final : public CppUserModBase
{
    static inline std::atomic<bool> BridgeRunning{false};

public:
    PyBridgeMod()
    {
        ModName = STR("PyBridgeMod");
        ModVersion = STR("1.0");
        ModDescription = STR("TCP/JSON bridge so Python scripts can drive UE4SS reflection calls");
        ModAuthors = STR("sewn404");
        Output::send<LogLevel::Verbose>(STR("PyBridgeMod: DLL loaded\n"));
    }

    ~PyBridgeMod() override
    {
        if (m_bridge)
        {
            m_bridge->Stop();
            m_bridge.reset();
        }
    }

    auto on_unreal_init() -> void override
    {
        auto* ObjectClass = UObjectGlobals::StaticFindObject<UObject*>(
            nullptr, nullptr, STR("/Script/CoreUObject.Object"));
        if (ObjectClass)
            Output::send<LogLevel::Verbose>(STR("PyBridgeMod: Unreal ready; found {}\n"), ObjectClass->GetFullName());
        else
            Output::send<LogLevel::Error>(STR("PyBridgeMod: UObject lookup failed\n"));

        Hook::FCallbackOptions HookOptions;
        HookOptions.OwnerModName = STR("PyBridgeMod");
        HookOptions.HookName = STR("PyBridgeQueuePump");
        const auto HookId = Hook::RegisterAActorTickPreCallback(
            [](auto&, AActor*, float)
            {
                DrainQueueOnGameThread();
            },
            HookOptions);

        if (HookId == Hook::ERROR_ID)
        {
            Output::send<LogLevel::Error>(STR("PyBridgeMod: could not register the actor tick hook — bridge will not process requests\n"));
            return;
        }

        m_bridge = std::make_unique<TcpBridge>(9000, &EnqueueAndWaitForGameThread);
        if (m_bridge->Start())
        {
            BridgeRunning = true;
            Output::send<LogLevel::Verbose>(STR("PyBridgeMod: listening on 127.0.0.1:9000\n"));
        }
        else
        {
            Output::send<LogLevel::Error>(STR("PyBridgeMod: failed to start TCP server\n"));
        }
    }

    auto on_ui_init() -> void override
    {
        register_tab(STR("Py Bridge"), &render_tab);
    }

private:
    std::unique_ptr<TcpBridge> m_bridge;

    static auto render_tab(CppUserModBase*) -> void
    {
        static bool ImGuiInitialized = false;
        if (!ImGuiInitialized)
        {
            UE4SS_ENABLE_IMGUI();
            ImGuiInitialized = true;
        }

        ImGui::TextUnformatted("PyBridgeMod");
        ImGui::Separator();
        ImGui::Text("TCP bridge: %s", BridgeRunning.load() ? "listening on 127.0.0.1:9000" : "not running");
        ImGui::Text("Commands processed: %llu", (unsigned long long)g_commandsProcessed.load());

        size_t pending;
        {
            std::lock_guard<std::mutex> lock(g_queueMutex);
            pending = g_queue.size();
        }
        ImGui::Text("Pending requests: %zu", pending);
    }
};

extern "C"
{
    __declspec(dllexport) RC::CppUserModBase* start_mod()
    {
        return new PyBridgeMod();
    }

    __declspec(dllexport) void uninstall_mod(RC::CppUserModBase* Mod)
    {
        delete Mod;
    }
}