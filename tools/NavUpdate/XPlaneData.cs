using System.Text.Json;

namespace NavUpdate;

public sealed record Navaid(string Id, string Region, LatLon Pos, double Freq);          // VOR MHz, NDB kHz
public sealed record Fix(string Id, string Region, string Airport, LatLon Pos);        // Airport "ENRT" or ICAO
public sealed record AirwaySeg(string From, string FromRegion, int FromType, string To, string ToRegion, int ToType,
                               bool High, string[] Names);
public sealed record Runway(string Name, LatLon Threshold);
public sealed record ProcLeg(string Kind, int RouteType, string Proc, string Transition, string FixId);

/// <summary>
/// X-Plane 12 navigation data (Custom Data, or Resources/default data): earth_nav.dat, earth_fix.dat,
/// earth_awy.dat, earth_aptmeta.dat and the per-airport CIFP files. Formats: X-Plane XP1100/1200 specs.
/// </summary>
public sealed class XPlaneData
{
    public string Cycle = "";
    public List<Navaid> Vors = [], Ndbs = [];
    public List<Fix> Fixes = [];
    public List<AirwaySeg> Airways = [];
    public Dictionary<string, LatLon> Airports = [];
    readonly string _dir;

    public XPlaneData(string dir)
    {
        _dir = dir;
        Cycle = ReadCycle(dir);
        LoadNav(Path.Combine(dir, "earth_nav.dat"));
        LoadFix(Path.Combine(dir, "earth_fix.dat"));
        LoadAwy(Path.Combine(dir, "earth_awy.dat"));
        LoadApt(Path.Combine(dir, "earth_aptmeta.dat"));
    }

    static string ReadCycle(string dir)
    {
        string json = Path.Combine(dir, "cycle.json");
        if (File.Exists(json))
        {
            using var doc = JsonDocument.Parse(File.ReadAllText(json));
            if (doc.RootElement.TryGetProperty("cycle", out var c)) return c.GetString() ?? "";
        }
        // fall back to the header: "1200 Version - data cycle 2611, build ..."
        foreach (var l in File.ReadLines(Path.Combine(dir, "earth_fix.dat")).Take(3))
        {
            int i = l.IndexOf("data cycle ", StringComparison.Ordinal);
            if (i >= 0) return new string(l[(i + 11)..].TakeWhile(char.IsDigit).ToArray());
        }
        return "";
    }

    /// <summary>data lines of an earth_*.dat: after the two header lines, up to "99"</summary>
    static IEnumerable<string[]> Rows(string path)
    {
        int n = 0;
        foreach (var raw in File.ReadLines(path))
        {
            if (n++ < 2) continue;
            var t = raw.Split(' ', StringSplitOptions.RemoveEmptyEntries);
            if (t.Length == 0) continue;
            if (t[0] == "99") yield break;
            yield return t;
        }
    }

    void LoadNav(string path)
    {
        foreach (var t in Rows(path))
        {
            // type lat lon elev freq range var ident terminal-region icao-region name...
            if (t.Length < 10 || (t[0] != "2" && t[0] != "3")) continue;
            var p = new LatLon(Geo.D(t[1]), Geo.D(t[2]));
            if (t[0] == "3") Vors.Add(new Navaid(t[7], t[9], p, int.Parse(t[4]) / 100.0));
            else Ndbs.Add(new Navaid(t[7], t[9], p, int.Parse(t[4])));
        }
    }

    void LoadFix(string path)
    {
        foreach (var t in Rows(path))
            if (t.Length >= 5) // lat lon ident airport|ENRT region ...
                Fixes.Add(new Fix(t[2], t[4], t[3], new LatLon(Geo.D(t[0]), Geo.D(t[1]))));
    }

    void LoadAwy(string path)
    {
        foreach (var t in Rows(path))
        {
            // id reg type id reg type direction level base top names (A-B-C)
            if (t.Length < 11) continue;
            Airways.Add(new AirwaySeg(t[0], t[1], int.Parse(t[2]), t[3], t[4], int.Parse(t[5]), t[7] == "2",
                                      t[10].Split('-', StringSplitOptions.RemoveEmptyEntries)));
        }
    }

    void LoadApt(string path)
    {
        if (!File.Exists(path)) return;
        foreach (var t in Rows(path))
            if (t.Length >= 4) Airports[t[0]] = new LatLon(Geo.D(t[2]), Geo.D(t[3]));
    }

    /// <summary>runways and SID / STAR legs of one airport (CIFP/ICAO.dat); null when there is no file</summary>
    public (List<Runway> Runways, List<ProcLeg> Legs)? Cifp(string icao)
    {
        string path = Path.Combine(_dir, "CIFP", icao + ".dat");
        if (!File.Exists(path)) return null;
        var rwys = new List<Runway>();
        var legs = new List<ProcLeg>();
        foreach (var l in File.ReadLines(path))
        {
            int c = l.IndexOf(':');
            if (c < 0) continue;
            string kind = l[..c];
            if (kind == "RWY")
            {
                // RWY:RW01 ,grad,ellips,elev,...;N40033209,E116370357,0000;
                var parts = l[(c + 1)..].Split(';');
                if (parts.Length < 2) continue;
                string name = parts[0].Split(',')[0].Trim();
                var ll = parts[1].Split(',');
                var lat = ll.Length > 1 ? Geo.ParseCifp(ll[0]) : null;
                var lon = ll.Length > 1 ? Geo.ParseCifp(ll[1]) : null;
                if (name.StartsWith("RW") && lat is not null && lon is not null)
                    rwys.Add(new Runway(name[2..], new LatLon(lat.Value, lon.Value)));
            }
            else if (kind is "SID" or "STAR")
            {
                // SID:seq,route type,ident,transition,fix,...
                var f = l[(c + 1)..].Split(',');
                if (f.Length < 5 || !int.TryParse(f[1].Trim(), out int rt)) continue;
                legs.Add(new ProcLeg(kind, rt, f[2].Trim(), f[3].Trim(), f[4].Trim()));
            }
        }
        return (rwys, legs);
    }
}
