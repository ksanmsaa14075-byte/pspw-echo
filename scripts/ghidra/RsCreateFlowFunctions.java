// Creates the missing Flow native/adapter functions found in notes/re/ (local re-analysis only).
// @category ReSkate
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.SourceType;

public class RsCreateFlowFunctions extends GhidraScript {
    private static final String[][] TARGETS = {
        {"02e34050", "rs_online_enabled_flow_native"},
        {"02f6a1a0", "rs_online_enabled_flow_native_b"},
        {"03301bd0", "rs_online_enabled_flow_adapter"},
        {"03301bc0", "rs_online_enabled_flow_adapter_args"},
        {"037964f0", "rs_online_enabled_flow_adapter_b"},
        {"037964e0", "rs_online_enabled_flow_adapter_args_b"},
        {"02ef11d0", "rs_flow_character_readiness"},
        {"035a2b80", "rs_flow_async_prepare_character_adapter_args"},
        {"035a2b90", "rs_flow_async_prepare_character_adapter"},
        {"036ef400", "rs_flow_entitlements_ready_adapter_args"},
        {"0367d140", "rs_flow_post_spawn_progression_adapter_args"},
        {"0367d1d0", "rs_flow_post_spawn_progression_adapter"},
        {"036ef230", "rs_flow_has_entitlement_adapter_args"},
        {"036ef320", "rs_flow_has_entitlement_adapter"},
        {"036ef4e0", "rs_flow_entitlements_ready_adapter"},
    };

    @Override
    public void run() throws Exception {
        for (String[] t : TARGETS) {
            Address a = toAddr(t[0]);
            Function f = getFunctionAt(a);
            if (f == null) {
                if (getFunctionContaining(a) != null) {
                    println("SKIP " + t[0] + ": inside " + getFunctionContaining(a).getName());
                    continue;
                }
                disassemble(a);
                f = createFunction(a, t[1]);
                println((f == null ? "FAILED " : "CREATED ") + t[0] + " " + t[1]);
            } else {
                f.setName(t[1], SourceType.USER_DEFINED);
                println("RENAMED " + t[0] + " " + t[1]);
            }
        }
    }
}
