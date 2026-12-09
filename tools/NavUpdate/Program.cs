using System.Text;
using NavUpdate;

// NavUpdate: refresh the navigation data of the EuroScope sector files from X-Plane 12's navigation data.
//
//   dotnet run --project tools/NavUpdate -- [options]
//
//   --xp <dir>       X-Plane navigation data: "X-Plane 12\Custom Data" (Navigraph / user updates) or
//                    "X-Plane 12\Resources\default data". Default: the Custom Data of the Steam install.
//   --sector <dir>   sector package root (the folder with ZBPE, ZGZU, ...). Default: current directory.
//   --fir ZBPE,...   only these FIRs. Default: every folder with <FIR>/<FIR>.sct.
//   --out <dir>      write the updated files under <dir>/<FIR>/ instead of over the originals (to compare).
//   --force          also when the X-Plane cycle is older than the one in the sector files.
//
// Updated: sct [VOR] [NDB] [FIXES] [HIGH AIRWAY] [LOW AIRWAY] (everything inside the area the FIR's
// sector file covers now), [AIRPORT] positions, [RUNWAY] thresholds, the AIRAC in [INFO], and ese
// [SIDSSTARS] from CIFP. Everything else (boundaries, positions, airspace, the plugin maps) is left as it is.

Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
var enc = Encoding.GetEncoding(936); // EuroScope reads sector files in the Windows ANSI code page (GBK)

string xpDir = @"K:\SteamLibrary\steamapps\common\X-Plane 12\Custom Data";
string root = Directory.GetCurrentDirectory();
string? outDir = null;
bool force = false;
var only = new List<string>();
for (int i = 0; i < args.Length; i++)
{
    string Next() => i + 1 < args.Length ? args[++i] : throw new ArgumentException($"{args[i]} needs a value");
    switch (args[i])
    {
        case "--xp": xpDir = Next(); break;
        case "--sector": root = Next(); break;
        case "--fir": only.AddRange(Next().Split(',', StringSplitOptions.RemoveEmptyEntries)); break;
        case "--out": outDir = Next(); break;
        case "--force": force = true; break;
        case "-h" or "--help":
            Console.WriteLine("NavUpdate [--xp <X-Plane nav data dir>] [--sector <package root>] [--fir ZBPE,ZSHA] [--out <dir>] [--force]");
            return 0;
        default: Console.Error.WriteLine($"unknown option {args[i]}"); return 2;
    }
}

if (!File.Exists(Path.Combine(xpDir, "earth_fix.dat")))
{
    Console.Error.WriteLine($"no X-Plane navigation data in {xpDir} (earth_fix.dat not found)");
    return 1;
}
// the package keeps its FIR folders in PRC\; a plain folder of <FIR>\<FIR>.sct works too
if (Directory.Exists(Path.Combine(root, "PRC"))) root = Path.Combine(root, "PRC");
var firs = Directory.GetDirectories(root)
    .Select(Path.GetFileName).OfType<string>()
    .Where(f => File.Exists(Path.Combine(root, f, f + ".sct")))
    .Where(f => only.Count == 0 || only.Contains(f, StringComparer.OrdinalIgnoreCase))
    .OrderBy(f => f, StringComparer.Ordinal).ToList();
if (firs.Count == 0)
{
    Console.Error.WriteLine($"no <FIR>/<FIR>.sct under {root}");
    return 1;
}

Console.WriteLine($"reading X-Plane data: {xpDir}");
var xp = new XPlaneData(xpDir);
Console.WriteLine($"  AIRAC {xp.Cycle}: {xp.Vors.Count} VOR, {xp.Ndbs.Count} NDB, {xp.Fixes.Count} fixes, {xp.Airways.Count} airway segments");

var up = new SectorUpdater(xp, enc);
int failed = 0;
foreach (var fir in firs)
{
    string sct = Path.Combine(root, fir, fir + ".sct"), ese = Path.Combine(root, fir, fir + ".ese");
    string? cur = SectorUpdater.SectorCycle(sct, enc);
    if (!force && cur is not null && xp.Cycle.Length == 4 && string.CompareOrdinal(xp.Cycle, cur) < 0)
    {
        Console.WriteLine($"{fir}: skipped - X-Plane data is AIRAC {xp.Cycle}, the sector is already {cur} (--force to write anyway)");
        failed++;
        continue;
    }
    string o = outDir is null ? Path.Combine(root, fir) : Path.Combine(outDir, fir);
    try
    {
        var st = up.Update(sct, ese, Path.Combine(o, fir + ".sct"), Path.Combine(o, fir + ".ese"));
        Console.WriteLine($"{fir}: {st}");
    }
    catch (Exception e)
    {
        Console.Error.WriteLine($"{fir}: {e.Message}");
        failed++;
    }
}
if (outDir is null && failed < firs.Count)
    Console.WriteLine("done. The JurinasSector map layers (waypoint / airway drawings) are not part of this update.");
return failed == 0 ? 0 : 1;
