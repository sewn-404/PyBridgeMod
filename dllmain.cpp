#include "TcpBridge.hpp" // must come first — see note in its header

#include <Mod/CppUserModBase.hpp>
#include <DynamicOutput/DynamicOutput.hpp>
#include <UE4SSProgram.hpp>
#include <Unreal/AActor.hpp>
#include <Unreal/Hooks/Hooks.hpp>
#include <Unreal/World.hpp>
#include <Unreal/UObjectGlobals.hpp>
#include <Unreal/UObject.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/CoreUObject/UObject/UnrealType.hpp>
#include <Unreal/CoreUObject/UObject/FStrProperty.hpp>
#include <Unreal/Engine/UDataTable.hpp>
#include <Unreal/FSoftObjectPath.hpp>
#include <Unreal/Core/Containers/FString.hpp>
#include <Unreal/Core/Containers/ScriptArray.hpp>
#include <imgui.h>

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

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

static std::string ObjectToHandle(const void* obj)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%p", obj);
    return buf;
}

static UObject* HandleToObject(const std::string& handle)
{
    void* ptr = nullptr;
    std::sscanf(handle.c_str(), "0x%p", &ptr);
    return reinterpret_cast<UObject*>(ptr);
}

static uintptr_t ParseAddress(const JsonValue& val)
{
    if (val.type == JsonValue::Type::Number)
        return static_cast<uintptr_t>(val.AsNumber());
    const std::string s = val.AsString();
    if (s.empty()) throw std::runtime_error("empty address");
    return static_cast<uintptr_t>(std::stoull(s, nullptr, 0));
}

static std::string AddressToHex(uintptr_t addr)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(addr));
    return buf;
}

// ===================== generic property read/write =====================

static JsonValue PropertyToJson(FProperty* prop, const void* container, int depth = 0);
static void JsonToProperty(FProperty* prop, void* container, const JsonValue& value, int depth = 0);

static JsonValue StructToJson(UStruct* structDef, const void* structPtr, int depth)
{
    JsonValue obj = JsonValue::MakeObject();
    if (!structDef || !structPtr) return obj;
    for (FProperty* field : TFieldRange<FProperty>(structDef, EFieldIterationFlags::None))
    {
        std::string fieldName = FStringToUtf8(field->GetName());
        try { obj[fieldName] = PropertyToJson(field, structPtr, depth + 1); }
        catch (...) { /* skip unsupported nested field */ }
    }
    return obj;
}

static void JsonToStruct(UStruct* structDef, void* structPtr, const JsonValue& value, int depth)
{
    if (!structDef || !structPtr || value.type != JsonValue::Type::Object)
        throw std::runtime_error("expected object for struct");
    for (FProperty* field : TFieldRange<FProperty>(structDef, EFieldIterationFlags::None))
    {
        std::string fieldName = FStringToUtf8(field->GetName());
        if (value.HasKey(fieldName))
            JsonToProperty(field, structPtr, value[fieldName], depth + 1);
    }
}

static JsonValue PropertyToJson(FProperty* prop, const void* container, int depth)
{
    if (depth > 8) throw std::runtime_error("max property recursion depth exceeded");

    void* mutContainer = const_cast<void*>(container);
    if (auto* p = CastField<FBoolProperty>(prop))
        return JsonValue::MakeBool(p->GetPropertyValueInContainer(mutContainer));
    if (auto* p = CastField<FByteProperty>(prop))
        return JsonValue::MakeNumber(*p->ContainerPtrToValuePtr<uint8_t>(mutContainer));
    if (auto* p = CastField<FIntProperty>(prop))
        return JsonValue::MakeNumber(*p->ContainerPtrToValuePtr<int32_t>(mutContainer));
    if (auto* p = CastField<FFloatProperty>(prop))
        return JsonValue::MakeNumber(*p->ContainerPtrToValuePtr<float>(mutContainer));
    if (auto* p = CastField<FDoubleProperty>(prop))
        return JsonValue::MakeNumber(*p->ContainerPtrToValuePtr<double>(mutContainer));
    if (auto* p = CastField<FStrProperty>(prop))
    {
        FString* s = p->ContainerPtrToValuePtr<FString>(mutContainer);
        return JsonValue::MakeString(FStringToUtf8(*s));
    }
    if (auto* p = CastField<FNameProperty>(prop))
    {
        FName* n = p->ContainerPtrToValuePtr<FName>(mutContainer);
        return JsonValue::MakeString(FStringToUtf8(n->ToString()));
    }
    if (auto* p = CastField<FObjectProperty>(prop))
    {
        UObject** objPtr = p->ContainerPtrToValuePtr<UObject*>(mutContainer);
        return JsonValue::MakeString(ObjectToHandle(*objPtr));
    }
    if (auto* p = CastField<FStructProperty>(prop))
    {
        UScriptStruct* structDef = p->GetStruct().Get();
        void* structPtr = p->ContainerPtrToValuePtr<void>(mutContainer);
        return StructToJson(structDef, structPtr, depth);
    }
    if (auto* p = CastField<FArrayProperty>(prop))
    {
        FScriptArray* arr = p->ContainerPtrToValuePtr<FScriptArray>(mutContainer);
        FProperty* inner = p->GetInner();
        JsonValue out = JsonValue::MakeArray();
        if (!arr || !inner) return out;

        const int32_t count = arr->Num();
        const int32_t elemSize = inner->GetElementSize();
        uint8_t* base = static_cast<uint8_t*>(arr->GetData());
        const int32_t innerOffset = inner->GetOffset_Internal();

        for (int32_t i = 0; i < count; ++i)
        {
            // ContainerPtrToValuePtr adds inner->GetOffset_Internal(), so subtract it from element address.
            void* elemContainer = (base + static_cast<size_t>(i) * elemSize) - innerOffset;
            out.arrayValue.push_back(PropertyToJson(inner, elemContainer, depth + 1));
        }
        return out;
    }
    if (auto* p = CastField<FMapProperty>(prop))
    {
        FScriptMap* map = p->ContainerPtrToValuePtr<FScriptMap>(mutContainer);
        FProperty* keyProp = p->GetKeyProp();
        FProperty* valProp = p->GetValueProp();
        FScriptMapLayout& layout = p->GetMapLayout();
        JsonValue out = JsonValue::MakeArray();
        if (!map || !keyProp || !valProp) return out;

        const int32_t maxIdx = map->GetMaxIndex();
        const int32_t keyOff = keyProp->GetOffset_Internal();
        const int32_t valOff = valProp->GetOffset_Internal();

        for (int32_t i = 0; i < maxIdx; ++i)
        {
            if (!map->IsValidIndex(i)) continue;
            uint8_t* pairPtr = static_cast<uint8_t*>(map->GetData(i, layout));
            if (!pairPtr) continue;
            JsonValue entry = JsonValue::MakeObject();
            entry["key"] = PropertyToJson(keyProp, pairPtr - keyOff, depth + 1);
            entry["value"] = PropertyToJson(valProp, (pairPtr + layout.ValueOffset) - valOff, depth + 1);
            out.arrayValue.push_back(entry);
        }
        return out;
    }
    throw std::runtime_error("unsupported property type: " + FStringToUtf8(prop->GetClass().GetName()));
}

static void JsonToProperty(FProperty* prop, void* container, const JsonValue& value, int depth)
{
    if (depth > 8) throw std::runtime_error("max property recursion depth exceeded");

    if (auto* p = CastField<FBoolProperty>(prop))
        { p->SetPropertyValueInContainer(container, value.AsBool()); return; }
    if (auto* p = CastField<FByteProperty>(prop))
        { *p->ContainerPtrToValuePtr<uint8_t>(container) = static_cast<uint8_t>(value.AsNumber()); return; }
    if (auto* p = CastField<FIntProperty>(prop))
        { *p->ContainerPtrToValuePtr<int32_t>(container) = static_cast<int32_t>(value.AsNumber()); return; }
    if (auto* p = CastField<FFloatProperty>(prop))
        { *p->ContainerPtrToValuePtr<float>(container) = static_cast<float>(value.AsNumber()); return; }
    if (auto* p = CastField<FDoubleProperty>(prop))
        { *p->ContainerPtrToValuePtr<double>(container) = value.AsNumber(); return; }
    if (auto* p = CastField<FStrProperty>(prop))
        { *p->ContainerPtrToValuePtr<FString>(container) = FString(Utf8ToWide(value.AsString()).c_str()); return; }
    if (auto* p = CastField<FNameProperty>(prop))
        { *p->ContainerPtrToValuePtr<FName>(container) = FName(Utf8ToWide(value.AsString()).c_str(), FNAME_Add); return; }
    if (auto* p = CastField<FObjectProperty>(prop))
        { *p->ContainerPtrToValuePtr<UObject*>(container) = HandleToObject(value.AsString()); return; }
    if (auto* p = CastField<FStructProperty>(prop))
    {
        UScriptStruct* structDef = p->GetStruct().Get();
        void* structPtr = p->ContainerPtrToValuePtr<void>(container);
        JsonToStruct(structDef, structPtr, value, depth);
        return;
    }
    if (auto* p = CastField<FArrayProperty>(prop))
    {
        if (value.type != JsonValue::Type::Array)
            throw std::runtime_error("expected array for TArray property");
        FScriptArray* arr = p->ContainerPtrToValuePtr<FScriptArray>(container);
        FProperty* inner = p->GetInner();
        if (!arr || !inner) throw std::runtime_error("invalid TArray property");

        const int32_t elemSize = inner->GetElementSize();
        const uint32_t elemAlign = static_cast<uint32_t>(inner->GetMinAlignment());
        const int32_t innerOffset = inner->GetOffset_Internal();

        arr->Empty(static_cast<int32_t>(value.arrayValue.size()), elemSize, elemAlign);
        if (!value.arrayValue.empty())
        {
            arr->AddZeroed(static_cast<int32_t>(value.arrayValue.size()), elemSize, elemAlign);
            uint8_t* base = static_cast<uint8_t*>(arr->GetData());
            for (size_t i = 0; i < value.arrayValue.size(); ++i)
            {
                void* elemContainer = (base + i * elemSize) - innerOffset;
                JsonToProperty(inner, elemContainer, value.arrayValue[i], depth + 1);
            }
        }
        return;
    }
    throw std::runtime_error("unsupported property type: " + FStringToUtf8(prop->GetClass().GetName()));
}

// ============================= hook event buffer =============================

struct HookEventRecord
{
    uint64_t seq = 0;
    std::string function;
    std::string object;
    std::string object_name;
};

static std::mutex g_hookMutex;
static std::unordered_set<std::string> g_hookFilters;
static std::deque<HookEventRecord> g_hookEvents;
static uint64_t g_hookSeq = 0;
static bool g_hookCallbackInstalled = false;
static constexpr size_t kMaxHookEvents = 500;

static void EnsureProcessEventHookInstalled()
{
    if (g_hookCallbackInstalled) return;
    g_hookCallbackInstalled = true;

    Hook::FCallbackOptions opts;
    opts.OwnerModName = STR("PyBridgeMod");
    opts.HookName = STR("PyBridgeEventTap");
    Hook::RegisterProcessEventPostCallback(
        [](auto&, UObject* obj, UFunction* func, void*)
        {
            if (!func) return;
            std::string fnName = FStringToUtf8(func->GetName());

            std::lock_guard<std::mutex> lock(g_hookMutex);
            if (g_hookFilters.empty()) return;

            bool matched = g_hookFilters.count("*") > 0 || g_hookFilters.count(fnName) > 0;
            if (!matched)
            {
                for (const auto& f : g_hookFilters)
                {
                    if (!f.empty() && fnName.find(f) != std::string::npos)
                    {
                        matched = true;
                        break;
                    }
                }
            }
            if (!matched) return;

            HookEventRecord rec;
            rec.seq = ++g_hookSeq;
            rec.function = std::move(fnName);
            rec.object = ObjectToHandle(obj);
            rec.object_name = obj ? FStringToUtf8(obj->GetName()) : "";

            if (g_hookEvents.size() >= kMaxHookEvents)
                g_hookEvents.pop_front();
            g_hookEvents.push_back(std::move(rec));
        },
        opts);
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

    JsonValue outParams = JsonValue::MakeObject();
    for (FProperty* param : TFieldRange<FProperty>(func, EFieldIterationFlags::None))
    {
        std::string paramName = FStringToUtf8(param->GetName());
        try { outParams[paramName] = PropertyToJson(param, buffer.data()); }
        catch (...) { /* skip unsupported types */ }
    }
    return Ok(outParams);
}

static JsonValue HandleGetDataTableRow(const JsonValue& args)
{
    UDataTable* table = static_cast<UDataTable*>(HandleToObject(args["table"].AsString()));
    if (!table) throw std::runtime_error("null DataTable handle");

    UScriptStruct* rowStruct = table->GetRowStruct().Get();
    if (!rowStruct) throw std::runtime_error("DataTable has no RowStruct");

    FName rowName(Utf8ToWide(args["row_name"].AsString()).c_str(), FNAME_Find);
    uint8_t* rowPtr = table->FindRowUnchecked(rowName);
    if (!rowPtr) throw std::runtime_error("row not found: " + args["row_name"].AsString());

    return Ok(StructToJson(rowStruct, rowPtr, 0));
}

static JsonValue HandleGetDataTableRows(const JsonValue& args)
{
    UDataTable* table = static_cast<UDataTable*>(HandleToObject(args["table"].AsString()));
    if (!table) throw std::runtime_error("null DataTable handle");

    UScriptStruct* rowStruct = table->GetRowStruct().Get();
    if (!rowStruct) throw std::runtime_error("DataTable has no RowStruct");

    JsonValue out = JsonValue::MakeObject();
    for (const auto& pair : table->GetRowMap())
    {
        std::string key = FStringToUtf8(pair.Key.ToString());
        if (pair.Value)
            out[key] = StructToJson(rowStruct, pair.Value, 0);
    }
    return Ok(out);
}

static JsonValue HandleConstructObject(const JsonValue& args)
{
    std::wstring classPath = Utf8ToWide(args["class_path"].AsString());
    UClass* cls = UObjectGlobals::StaticFindObject<UClass*>(nullptr, nullptr, classPath.c_str());
    if (!cls) throw std::runtime_error("class not found: " + args["class_path"].AsString());

    UObject* outer = args.HasKey("outer") && !args["outer"].AsString().empty()
        ? HandleToObject(args["outer"].AsString())
        : UObjectGlobals::FindFirstOf(STR("GameInstance"));
    if (!outer) throw std::runtime_error("no valid Outer object");

    FStaticConstructObjectParameters params(cls, outer);
    UObject* obj = UObjectGlobals::StaticConstructObject(params);
    if (!obj) throw std::runtime_error("StaticConstructObject failed");

    JsonValue data = JsonValue::MakeObject();
    data["handle"] = JsonValue::MakeString(ObjectToHandle(obj));
    data["full_name"] = JsonValue::MakeString(FStringToUtf8(obj->GetFullName()));
    return Ok(data);
}

static JsonValue HandleSpawnActor(const JsonValue& args)
{
    std::wstring classPath = Utf8ToWide(args["class_path"].AsString());
    UClass* cls = UObjectGlobals::StaticFindObject<UClass*>(nullptr, nullptr, classPath.c_str());
    if (!cls) throw std::runtime_error("actor class not found: " + args["class_path"].AsString());

    UWorld* world = nullptr;
    if (args.HasKey("world") && !args["world"].AsString().empty())
    {
        world = static_cast<UWorld*>(HandleToObject(args["world"].AsString()));
    }
    else if (AActor* anyActor = static_cast<AActor*>(UObjectGlobals::FindFirstOf(STR("PlayerController"))))
    {
        world = anyActor->GetWorld();
    }
    if (!world) throw std::runtime_error("no UWorld found");

    FVector loc{0.0f, 0.0f, 0.0f};
    if (args.HasKey("location") && args["location"].type == JsonValue::Type::Object)
    {
        const auto& l = args["location"];
        if (l.HasKey("X")) loc.SetX(static_cast<float>(l["X"].AsNumber()));
        if (l.HasKey("Y")) loc.SetY(static_cast<float>(l["Y"].AsNumber()));
        if (l.HasKey("Z")) loc.SetZ(static_cast<float>(l["Z"].AsNumber()));
    }

    FRotator rot{0.0f, 0.0f, 0.0f};
    if (args.HasKey("rotation") && args["rotation"].type == JsonValue::Type::Object)
    {
        const auto& r = args["rotation"];
        if (r.HasKey("Pitch")) rot.SetPitch(static_cast<float>(r["Pitch"].AsNumber()));
        if (r.HasKey("Yaw"))   rot.SetYaw(static_cast<float>(r["Yaw"].AsNumber()));
        if (r.HasKey("Roll"))  rot.SetRoll(static_cast<float>(r["Roll"].AsNumber()));
    }

    AActor* spawned = world->SpawnActor(cls, &loc, &rot);
    if (!spawned) throw std::runtime_error("SpawnActor failed");

    JsonValue data = JsonValue::MakeObject();
    data["handle"] = JsonValue::MakeString(ObjectToHandle(spawned));
    data["full_name"] = JsonValue::MakeString(FStringToUtf8(spawned->GetFullName()));
    return Ok(data);
}

static JsonValue HandleRegisterHook(const JsonValue& args)
{
    EnsureProcessEventHookInstalled();
    std::string filter = args["function"].AsString();
    if (filter.empty()) throw std::runtime_error("function filter cannot be empty");

    std::lock_guard<std::mutex> lock(g_hookMutex);
    g_hookFilters.insert(filter);
    return Ok(JsonValue::MakeNumber(static_cast<double>(g_hookFilters.size())));
}

static JsonValue HandleUnregisterHook(const JsonValue& args)
{
    std::string filter = args["function"].AsString();
    std::lock_guard<std::mutex> lock(g_hookMutex);
    if (filter == "*" || filter.empty())
        g_hookFilters.clear();
    else
        g_hookFilters.erase(filter);
    return Ok(JsonValue::MakeNumber(static_cast<double>(g_hookFilters.size())));
}

static JsonValue HandlePollEvents(const JsonValue& args)
{
    bool clear = args.HasKey("clear") ? args["clear"].AsBool(true) : true;
    JsonValue arr = JsonValue::MakeArray();

    std::lock_guard<std::mutex> lock(g_hookMutex);
    for (const auto& rec : g_hookEvents)
    {
        JsonValue item = JsonValue::MakeObject();
        item["seq"] = JsonValue::MakeNumber(static_cast<double>(rec.seq));
        item["function"] = JsonValue::MakeString(rec.function);
        item["object"] = JsonValue::MakeString(rec.object);
        item["object_name"] = JsonValue::MakeString(rec.object_name);
        arr.arrayValue.push_back(item);
    }
    if (clear)
        g_hookEvents.clear();

    return Ok(arr);
}

static JsonValue HandleGetModuleBase(const JsonValue& args)
{
    std::string mod = args.HasKey("module") ? args["module"].AsString() : "";
    HMODULE h = mod.empty() ? GetModuleHandleW(nullptr) : GetModuleHandleW(Utf8ToWide(mod).c_str());
    if (!h) throw std::runtime_error("module not found: " + mod);
    return Ok(JsonValue::MakeString(AddressToHex(reinterpret_cast<uintptr_t>(h))));
}

static JsonValue HandleReadMemory(const JsonValue& args)
{
    uintptr_t addr = ParseAddress(args["address"]);
    size_t size = static_cast<size_t>(args["size"].AsNumber());
    if (size == 0 || size > 4096) throw std::runtime_error("size must be 1..4096");

    std::vector<uint8_t> buf(size);
    std::memcpy(buf.data(), reinterpret_cast<const void*>(addr), size);

    std::string hex;
    hex.reserve(size * 3);
    for (size_t i = 0; i < size; ++i)
    {
        char tmp[4];
        std::snprintf(tmp, sizeof(tmp), i ? " %02X" : "%02X", buf[i]);
        hex += tmp;
    }
    return Ok(JsonValue::MakeString(hex));
}

static JsonValue HandleWriteMemory(const JsonValue& args)
{
    uintptr_t addr = ParseAddress(args["address"]);
    std::string hex = args["hex_bytes"].AsString();

    std::vector<uint8_t> bytes;
    std::string clean;
    for (char c : hex)
    {
        if (std::isxdigit(static_cast<unsigned char>(c)))
            clean.push_back(c);
    }
    if (clean.empty() || (clean.size() % 2) != 0)
        throw std::runtime_error("invalid hex_bytes string");

    bytes.reserve(clean.size() / 2);
    for (size_t i = 0; i < clean.size(); i += 2)
    {
        unsigned int b = 0;
        std::sscanf(clean.c_str() + i, "%2x", &b);
        bytes.push_back(static_cast<uint8_t>(b));
    }

    DWORD oldProtect = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), bytes.size(), PAGE_EXECUTE_READWRITE, &oldProtect))
        throw std::runtime_error("VirtualProtect failed");

    std::memcpy(reinterpret_cast<void*>(addr), bytes.data(), bytes.size());
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(addr), bytes.size());

    DWORD ignored = 0;
    VirtualProtect(reinterpret_cast<void*>(addr), bytes.size(), oldProtect, &ignored);
    return Ok(JsonValue::MakeNumber(static_cast<double>(bytes.size())));
}

static JsonValue Dispatch(const JsonValue& request)
{
    std::string cmd = request["cmd"].AsString();
    const JsonValue& args = request["args"];

    if (cmd == "ping")              return HandlePing(args);
    if (cmd == "find_object")       return HandleFindObject(args);
    if (cmd == "find_first_of")     return HandleFindFirstOf(args);
    if (cmd == "find_all_of")       return HandleFindAllOf(args);
    if (cmd == "get_property")      return HandleGetProperty(args);
    if (cmd == "set_property")      return HandleSetProperty(args);
    if (cmd == "call_function")     return HandleCallFunction(args);
    if (cmd == "get_datatable_row") return HandleGetDataTableRow(args);
    if (cmd == "get_datatable_rows")return HandleGetDataTableRows(args);
    if (cmd == "construct_object")  return HandleConstructObject(args);
    if (cmd == "spawn_actor")       return HandleSpawnActor(args);
    if (cmd == "register_hook")     return HandleRegisterHook(args);
    if (cmd == "unregister_hook")   return HandleUnregisterHook(args);
    if (cmd == "poll_events")       return HandlePollEvents(args);
    if (cmd == "get_module_base")   return HandleGetModuleBase(args);
    if (cmd == "read_memory")       return HandleReadMemory(args);
    if (cmd == "write_memory")      return HandleWriteMemory(args);

    throw std::runtime_error("unknown command: " + cmd);
}

// ===================== game-thread queue =====================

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
    return future.get();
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
        ModVersion = STR("2.0");
        ModDescription = STR("TCP/JSON bridge so Python scripts can drive UE4SS reflection, hooks, DataTables, spawning, and memory.");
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

        ImGui::TextUnformatted("PyBridgeMod v2.0");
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
