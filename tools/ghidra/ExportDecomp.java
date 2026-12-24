// Ghidra headless script: create functions at the given entry points,
// decompile everything and write one C-like file per program.
//
// Arguments: <entries.txt> <out.c>
//   entries.txt: lines "ADDR NAME" (hex address, symbol name)
//@category Export
import java.io.*;
import java.util.*;

import ghidra.app.decompiler.*;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;

public class ExportDecomp extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        File entries = new File(args[0]);
        File out = new File(args[1]);
        AddressSpace space = currentProgram.getAddressFactory().getDefaultAddressSpace();
        List<Address> addrs = new ArrayList<>();
        try (BufferedReader r = new BufferedReader(new FileReader(entries))) {
            String line;
            while ((line = r.readLine()) != null) {
                line = line.trim();
                if (line.isEmpty()) continue;
                String[] p = line.split("\\s+");
                Address a = space.getAddress(Long.parseLong(p[0], 16));
                addrs.add(a);
                disassemble(a);
                Function f = getFunctionAt(a);
                if (f == null) f = createFunction(a, p.length > 1 ? p[1] : null);
                else if (p.length > 1) f.setName(p[1], SourceType.USER_DEFINED);
            }
        }
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        try (PrintWriter w = new PrintWriter(new FileWriter(out))) {
            for (Address a : addrs) {
                Function f = getFunctionAt(a);
                if (f == null) continue;
                DecompileResults res = di.decompileFunction(f, 60, monitor);
                w.println("// ==== " + f.getName() + " @ " + a);
                if (res != null && res.decompileCompleted()) w.println(res.getDecompiledFunction().getC());
                else w.println("// decompilation failed");
            }
        }
    }
}
