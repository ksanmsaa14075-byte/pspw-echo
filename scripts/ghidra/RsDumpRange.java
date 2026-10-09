// Read-only: prints instructions around the GOT write of 010ac909 (FUN_010aa360) and their refs.
// Lecture seule : aucun renommage, aucune création de fonction.
// @category ReSkate
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.listing.InstructionIterator;

public class RsDumpRange extends GhidraScript {
    private static final String START = "010ac7c0";
    private static final String END = "010aca40";

    @Override
    public void run() throws Exception {
        Address start = toAddr(START);
        Address end = toAddr(END);
        InstructionIterator it = currentProgram.getListing().getInstructions(start, true);
        while (it.hasNext()) {
            Instruction ins = it.next();
            Address a = ins.getAddress();
            if (a.compareTo(end) > 0) {
                break;
            }
            String refs = "";
            for (var r : ins.getReferencesFrom()) {
                refs += " -> " + r.getToAddress() + " (" + r.getReferenceType() + ")";
            }
            println(a + "  " + ins.toString() + refs);
        }
    }
}
