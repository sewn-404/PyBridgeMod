"""Template Python script for PyBridgeMod (127.0.0.1:9000).

Start SAOFB with PyBridgeMod enabled, load into a map, then run:
    python example_template.py
"""

from ue4ss_bridge import UE4SSBridge


def main():
    bridge = UE4SSBridge(host="127.0.0.1", port=9000, timeout=5.0)
    bridge.connect()
    try:
        # 1. Verify connection
        print("ping:", bridge.ping())

        # 2. Find the first live instance of a class by short name
        pc = bridge.find_first_of("PlayerController")
        print("PlayerController:", pc["full_name"], f"({pc['handle']})")

        # 3. Find all live instances of a class
        all_pcs = bridge.find_all_of("PlayerController")
        print(f"All PlayerControllers ({len(all_pcs)}):")
        for entry in all_pcs:
            print(" ", entry["full_name"], f"({entry['handle']})")

        # 4. Find an object by full path (example: CDO)
        bp_lib = bridge.find_object("/Script/VOS_Product.Default__VGBlueprintLibrary")
        print("VGBlueprintLibrary CDO:", bp_lib["full_name"])

        # 5. Read a scalar property (bool / int / float / double / str / FName / object handle)
        status_param = bridge.find_first_of("VGStatusParam")
        exp_limit = bridge.get_property(status_param["handle"], "m_experience_limit")
        print("m_experience_limit:", exp_limit)

        # 6. Write a scalar property
        bridge.set_property(status_param["handle"], "m_experience_limit", 2147483647)

        # 7. Call a UFunction (returns a dict of all out-params + ReturnValue)
        res = bridge.call_function(bp_lib["handle"], "GetCharacterLevelCap")
        print("GetCharacterLevelCap:", res)

        # Example: call a UFunction with input parameters
        # res = bridge.call_function(
        #     pc["handle"],
        #     "SomeFunctionName",
        #     ParamA=123,
        #     ParamB=True,
        # )
        # print("Result:", res)
    finally:
        bridge.close()


if __name__ == "__main__":
    main()
