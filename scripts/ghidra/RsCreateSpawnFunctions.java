// Creates the functions Ghidra missed around the client spawn machine (notes/re/runtime_client_tick.md): every
// `push rbp; mov rbp,rsp` start after padding in the listed ranges, plus known leaf functions. Local re-analysis only.
// Run from the Script Manager (GUI); no headless needed.
// @category ReSkate
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.SourceType;

public class RsCreateSpawnFunctions extends GhidraScript {
    // [start, end) ranges where the baseline flags (0x0d2fc074..77) and the spawn gate state (+0xff64) are written.
    private static final long[][] RANGES = {
        {0x06759000L, 0x0675c600L},
        {0x0a0a3000L, 0x0a0a6000L},
    };
    // Leaf functions read by the spawn machine (raw disassembly, no prologue).
    private static final String[][] LEAVES = {
        {"06756b10", "rs_spawn_baseline_ready"},   // byte[0x0d2fc077] != 0 || byte[0x0d2fc075] == 0
        {"06756b30", "rs_spawn_phase4_gate"},      // jmp [[0x0d4d9280]]->vtable[+0x38]
        {"0a0a4b40", "rs_spawn_gate_ready"},       // dword[this+0xff24] == 2
        {"067923b0", "rs_connection_idle"},        // dword[this+0x120] == 0
    };

    private boolean isPadding(int b) {
        return b == 0x90 || b == 0xcc || b == 0xc3;
    }

    private void create(Address a, String name) throws Exception {
        Function f = getFunctionAt(a);
        if (f != null) {
            if (name != null)
                f.setName(name, SourceType.USER_DEFINED);
            println("EXISTS " + a + " " + f.getName());
            return;
        }
        if (getFunctionContaining(a) != null) {
            println("SKIP " + a + ": inside " + getFunctionContaining(a).getName());
            return;
        }
        disassemble(a);
        f = createFunction(a, name);
        println((f == null ? "FAILED " : "CREATED ") + a + (f == null ? "" : " " + f.getName()));
    }

    @Override
    public void run() throws Exception {
        for (String[] l : LEAVES)
            create(toAddr(l[0]), l[1]);
        for (long[] r : RANGES) {
            for (long p = r[0] + 1; p + 4 <= r[1]; p++) {
                if (monitor.isCancelled())
                    return;
                Address a = toAddr(p);
                byte[] b = getBytes(a.subtract(1), 5);
                if (isPadding(b[0] & 0xff) && (b[1] & 0xff) == 0x55 && (b[2] & 0xff) == 0x48 && (b[3] & 0xff) == 0x89 &&
                    (b[4] & 0xff) == 0xe5)
                    create(a, null);
            }
        }
    }
}
