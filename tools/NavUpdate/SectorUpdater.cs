using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;

namespace NavUpdate;

/// <summary>A sector file (.sct / .ese) as its header and its [SECTIONS], each kept as text lines</summary>
public sealed class SectionFile
{
    public readonly List<string> Head = [];
    public readonly List<(string Name, List<string> Body)> Sections = [];
    public string NewLine = "\r\n";

    public static SectionFile Read(string path, Encoding enc)
    {
        var f = new SectionFile();
        string text = File.ReadAllText(path, enc);
        f.NewLine = text.Contains("\r\n") ? "\r\n" : "\n";
        List<string> cur = f.Head;
        foreach (var l in text.Replace("\r\n", "\n").Split('\n'))
        {
            if (l.StartsWith('[') && l.TrimEnd().EndsWith(']'))
            {
                cur = [];
                f.Sections.Add((l.TrimEnd(), cur));
            }
            else cur.Add(l);
        }
        return f;
    }

    public List<string>? Body(string name) => Sections.FirstOrDefault(s => s.Name == name).Body;

    /// <summary>new content for a section; a blank line stays between it and the next section</summary>
    public void Replace(string name, IEnumerable<string> lines)
    {
        var body = Body(name);
        if (body is null) return;
        bool blank = body.Count > 0 && body[^1].Length == 0;
        body.Clear();
        body.AddRange(lines);
        if (blank) body.Add("");
    }

    public void Write(string path, Encoding enc)
    {
        var all = new List<string>(Head);
        foreach (var (n, b) in Sections) { all.Add(n); all.AddRange(b); }
        File.WriteAllText(path, string.Join(NewLine, all), enc);
    }
}

public sealed class Stats
{
    public int Vor, Ndb, Fix, Awy, Apt, Rwy, Proc, ProcAirports, ProcKept, MissingFixes;
    public override string ToString() =>
        $"VOR {Vor}, NDB {Ndb}, fixes {Fix}, airway segments {Awy}, airports {Apt}, runways {Rwy}, " +
        $"SID/STAR {Proc} ({ProcAirports} airports from CIFP, {ProcKept} lines kept for airports without CIFP)" +
        (MissingFixes > 0 ? $", procedure fixes added {MissingFixes}" : "");
}

/// <summary>Updates the navigation part of one FIR's .sct / .ese from X-Plane data</summary>
public sealed class SectorUpdater(XPlaneData xp, Encoding enc)
{
    const double Margin = 1.0; // degrees around the FIR boundary
    static readonly Regex RunwayFix = new(@"^(RW|DER?)\d{2}[LRCB]?$");
    static readonly CultureInfo Inv = CultureInfo.InvariantCulture;

    public Stats Update(string sctPath, string esePath, string sctOut, string eseOut)
    {
        var st = new Stats();
        var sct = SectionFile.Read(sctPath, enc);
        var ese = File.Exists(esePath) ? SectionFile.Read(esePath, enc) : null;

        // ---- the area: the FIR boundary ([ARTCC]) and a margin; without one, what [AIRPORT] lists
        var box = new Box();
        foreach (var l in sct.Body("[ARTCC]") ?? [])
            foreach (var p in Coords(l)) box.Add(p);
        if (box.Empty)
            foreach (var l in sct.Body("[AIRPORT]") ?? [])
                foreach (var p in Coords(l)) box.Add(p);
        if (box.Empty) throw new InvalidDataException("no coordinates in the sector file");
        box = box.Grow(Margin);
        var icaos = (sct.Body("[AIRPORT]") ?? []).Select(l => l.Split(' ', StringSplitOptions.RemoveEmptyEntries))
            .Where(t => t.Length >= 4 && !t[0].StartsWith(';')).Select(t => t[0]).Distinct().ToList();

        // ---- navaids and fixes: en-route ones inside the area, the terminal ones of the sector's airports,
        // and whatever the sector lists now outside the area (the maps may draw it), at its new position
        static List<(string Id, LatLon Pos)> Listed(List<string>? body) =>
            (body ?? []).Select(l => l.Split(' ', StringSplitOptions.RemoveEmptyEntries))
                .Where(t => t.Length >= 3 && Geo.ParseSct(t[^2]) is not null && Geo.ParseSct(t[^1]) is not null)
                .Select(t => (t[0], new LatLon(Geo.ParseSct(t[^2])!.Value, Geo.ParseSct(t[^1])!.Value))).ToList();
        List<T> Pick<T>(IEnumerable<T> all, List<(string Id, LatLon Pos)> listed, Func<T, string> id, Func<T, LatLon> pos,
                        Func<T, bool> inArea)
        {
            var picked = all.Where(inArea).ToList();
            var byId = all.GroupBy(id).ToDictionary(g => g.Key, g => g.ToList());
            foreach (var (lid, lpos) in listed)
            {
                if (box.Contains(lpos) || !byId.TryGetValue(lid, out var cands)) continue;
                var best = cands.MinBy(c => Math.Abs(pos(c).Lat - lpos.Lat) + Math.Abs(pos(c).Lon - lpos.Lon))!;
                if (Math.Abs(pos(best).Lat - lpos.Lat) + Math.Abs(pos(best).Lon - lpos.Lon) < 1.0) picked.Add(best);
            }
            return picked.DistinctBy(x => (id(x), Key(pos(x)))).OrderBy(id, StringComparer.Ordinal).ToList();
        }
        var vors = Pick(xp.Vors, Listed(sct.Body("[VOR]")), v => v.Id, v => v.Pos, v => box.Contains(v.Pos));
        var ndbs = Pick(xp.Ndbs, Listed(sct.Body("[NDB]")), v => v.Id, v => v.Pos, v => box.Contains(v.Pos));
        var fixes = Pick(xp.Fixes, Listed(sct.Body("[FIXES]")), f => f.Id, f => f.Pos,
                         f => f.Airport == "ENRT" ? box.Contains(f.Pos) : icaos.Contains(f.Airport));
        // a point the X-Plane data does not have (e.g. a DME arc fix of an older procedure, a navaid of a newer
        // cycle) keeps its old line: the maps and the kept procedures may still use it
        static List<string> Merge(IEnumerable<(string Id, string Line)> picked, List<string>? old)
        {
            var lines = picked.ToList();
            var have = new HashSet<string>(lines.Select(x => x.Id));
            foreach (var l in old ?? [])
                if (l.Split(' ', StringSplitOptions.RemoveEmptyEntries) is { Length: >= 3 } t && !t[0].StartsWith(';') && !have.Contains(t[0]))
                    lines.Add((t[0], l));
            return lines.OrderBy(x => x.Id, StringComparer.Ordinal).Select(x => x.Line).ToList();
        }
        var vorLines = Merge(vors.Select(v => (v.Id, $"{v.Id} {v.Freq.ToString("0.00", Inv)} {Geo.Ll(v.Pos)}")), sct.Body("[VOR]"));
        var ndbLines = Merge(ndbs.Select(v => (v.Id, $"{v.Id} {v.Freq.ToString("0.00", Inv)} {Geo.Ll(v.Pos)}")), sct.Body("[NDB]"));
        var oldFixes = sct.Body("[FIXES]")?.ToList();
        sct.Replace("[VOR]", vorLines);
        sct.Replace("[NDB]", ndbLines);
        st.Vor = vorLines.Count; st.Ndb = ndbLines.Count;

        // ---- airways: every segment with an end inside
        var byFix = Index(xp.Fixes.Where(f => f.Airport == "ENRT"), f => (f.Id, f.Region), f => f.Pos);
        var byVor = Index(xp.Vors, v => (v.Id, v.Region), v => v.Pos);
        var byNdb = Index(xp.Ndbs, v => (v.Id, v.Region), v => v.Pos);
        LatLon? At(string id, string reg, int type) =>
            (type switch { 3 => byVor, 2 => byNdb, _ => byFix }).TryGetValue((id, reg), out var p) ? p : null;
        var high = new List<(string, string)>();
        var low = new List<(string, string)>();
        var seen = new HashSet<string>();
        foreach (var a in xp.Airways)
        {
            var p = At(a.From, a.FromRegion, a.FromType);
            var q = At(a.To, a.ToRegion, a.ToType);
            if (p is null || q is null || (!box.Contains(p.Value) && !box.Contains(q.Value))) continue;
            foreach (var n in a.Names)
                if (seen.Add($"{a.High}|{n}|{a.From}|{a.To}"))
                    (a.High ? high : low).Add((n, $"{n} {Geo.Ll(p.Value)} {Geo.Ll(q.Value)}"));
        }
        sct.Replace("[HIGH AIRWAY]", high.OrderBy(x => x.Item1, StringComparer.Ordinal).Select(x => x.Item2));
        sct.Replace("[LOW AIRWAY]", low.OrderBy(x => x.Item1, StringComparer.Ordinal).Select(x => x.Item2));
        st.Awy = high.Count + low.Count;

        // ---- airports (the ones the sector has) and their runways
        double magvar = MagVar(sct);
        var aptLines = sct.Body("[AIRPORT]") ?? [];
        var newApt = new List<string>();
        foreach (var l in aptLines.Where(l => l.Trim().Length > 0 && !l.StartsWith(';')))
        {
            var t = l.Split(' ', StringSplitOptions.RemoveEmptyEntries);
            if (t.Length < 4) { newApt.Add(l); continue; }
            if (xp.Airports.TryGetValue(t[0], out var pos))
            {
                newApt.Add(string.Join(' ', new[] { t[0], t[1], Geo.Ll(pos) }.Concat(t.Skip(4))));
                st.Apt++;
            }
            else newApt.Add(l);
        }
        sct.Replace("[AIRPORT]", newApt);

        var rwyLines = sct.Body("[RUNWAY]") ?? [];
        var aptName = new Dictionary<string, string>();
        var oldRwy = new Dictionary<string, List<string>>();
        var oldHdg = new Dictionary<(string, string, string), (string, string)>();
        foreach (var l in rwyLines.Where(l => l.Trim().Length > 0))
        {
            var t = l.Split(' ', StringSplitOptions.RemoveEmptyEntries);
            if (t.Length < 9) continue;
            aptName.TryAdd(t[8], string.Join(' ', t.Skip(9)));
            if (!oldRwy.TryGetValue(t[8], out var lst)) oldRwy[t[8]] = lst = [];
            lst.Add(l);
            // the headings the sector has now (magnetic, per airport): kept for the runways it already has
            oldHdg[(t[8], t[0], t[1])] = (t[2], t[3]);
            oldHdg[(t[8], t[1], t[0])] = (t[3], t[2]);
        }
        var cifp = icaos.Distinct().ToDictionary(i => i, xp.Cifp);
        var newRwy = new List<string>();
        foreach (var icao in icaos)
        {
            var rw = cifp[icao]?.Runways;
            if (rw is null || rw.Count == 0) { newRwy.AddRange(oldRwy.GetValueOrDefault(icao) ?? []); continue; }
            var done = new HashSet<string>();
            foreach (var r in rw)
            {
                if (done.Contains(r.Name)) continue;
                var o = rw.FirstOrDefault(x => x.Name == Opposite(r.Name));
                if (o is null)
                {
                    // a one-way runway: the data has only its usable end, the sector file needs both
                    var old = oldRwy.GetValueOrDefault(icao)?.Find(l => l.Split(' ', StringSplitOptions.RemoveEmptyEntries)[..2].Contains(r.Name));
                    if (old is not null) newRwy.Add(old);
                    continue;
                }
                done.Add(r.Name); done.Add(o.Name);
                var (h1, h2) = oldHdg.TryGetValue((icao, r.Name, o.Name), out var h)
                    ? h : (Heading(r.Threshold, o.Threshold, magvar), Heading(o.Threshold, r.Threshold, magvar));
                string name = aptName.GetValueOrDefault(icao, "");
                newRwy.Add($"{r.Name} {o.Name} {h1} {h2} {Geo.Ll(r.Threshold)} {Geo.Ll(o.Threshold)} {icao}{(name.Length > 0 ? " " + name : "")}");
                st.Rwy++;
            }
        }
        sct.Replace("[RUNWAY]", newRwy);

        // ---- SIDs and STARs (ese), for the airports of the sector
        var procFixes = new HashSet<string>();
        if (ese?.Body("[SIDSSTARS]") is { } ss)
        {
            var kept = ss.Where(l => l.Trim().Length > 0).ToList();
            var procAirports = kept.Select(l => l.Split(':')).Where(f => f.Length > 2).Select(f => f[1])
                                   .Concat(icaos).Distinct().OrderBy(x => x, StringComparer.Ordinal).ToList();
            var outLines = new List<string>();
            foreach (var icao in procAirports)
            {
                var data = cifp.TryGetValue(icao, out var c) ? c : xp.Cifp(icao);
                var lines = data is null ? [] : Procedures(icao, data.Value.Runways, data.Value.Legs);
                if (lines.Count == 0)
                {
                    var old = kept.Where(l => l.Split(':') is { Length: > 2 } f && f[1] == icao).ToList();
                    outLines.AddRange(old);
                    st.ProcKept += old.Count;
                    continue;
                }
                st.ProcAirports++;
                st.Proc += lines.Count;
                outLines.AddRange(lines);
                foreach (var l in lines) foreach (var fx in l.Split(':')[^1].Split(' ')) procFixes.Add(fx);
            }
            ese.Replace("[SIDSSTARS]", outLines);
        }

        // procedure fixes outside the box (rare): add them from the airport's terminal fixes
        var known = new HashSet<string>(fixes.Select(f => f.Id).Concat(vorLines.Select(l => l.Split(' ')[0]))
                                        .Concat(ndbLines.Select(l => l.Split(' ')[0]))
                                        .Concat((oldFixes ?? []).Select(l => l.Split(' ')[0])));
        foreach (var id in procFixes.Where(id => !known.Contains(id)))
        {
            var f = xp.Fixes.FirstOrDefault(x => x.Id == id && icaos.Contains(x.Airport)) ?? xp.Fixes.FirstOrDefault(x => x.Id == id);
            if (f is null) continue;
            fixes.Add(f);
            st.MissingFixes++;
        }
        var fixLines = Merge(fixes.Select(f => (f.Id, $"{f.Id} {Geo.Ll(f.Pos)}")), oldFixes);
        sct.Replace("[FIXES]", fixLines);
        st.Fix = fixLines.Count;

        // ---- the AIRAC in [INFO]
        var info = sct.Body("[INFO]");
        if (info is { Count: > 0 } && xp.Cycle.Length > 0)
            info[0] = Regex.Replace(info[0], @"AIRAC \d{4}", "AIRAC " + xp.Cycle);

        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(sctOut))!);
        sct.Write(sctOut, enc);
        if (ese is not null)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(eseOut))!);
            ese.Write(eseOut, enc);
        }
        return st;
    }

    /// <summary>AIRAC cycle written in the sector's [INFO] ("CAN-sector ZBPE AIRAC 2612"), or null</summary>
    public static string? SectorCycle(string sctPath, Encoding enc)
    {
        var info = SectionFile.Read(sctPath, enc).Body("[INFO]");
        var m = info is { Count: > 0 } ? Regex.Match(info[0], @"AIRAC (\d{4})") : Match.Empty;
        return m.Success ? m.Groups[1].Value : null;
    }

    /// <summary>ES lines of one airport: SID/STAR:ICAO:RWY:NAME:FIX FIX ...</summary>
    static List<string> Procedures(string icao, List<Runway> runways, List<ProcLeg> legs)
    {
        var outLines = new List<string>();
        var rwyNames = runways.Select(r => r.Name).ToList();
        foreach (var kind in new[] { "SID", "STAR" })
        {
            // ARINC 424 route types. SID: 1/4 runway transition, 2/5 common route.
            // STAR: 2/5/8 common route, 3/6/9 runway transition. En-route transitions are left out.
            var rwyTypes = kind == "SID" ? new[] { 1, 4 } : new[] { 3, 6, 9 };
            var comTypes = kind == "SID" ? new[] { 2, 5 } : new[] { 2, 5, 8 };
            var lines = new List<(string Rwy, string Name, string Text)>();
            foreach (var proc in legs.Where(l => l.Kind == kind).GroupBy(l => l.Proc))
            {
                var rt = proc.Where(l => rwyTypes.Contains(l.RouteType)).GroupBy(l => l.Transition).ToList();
                var cm = proc.Where(l => comTypes.Contains(l.RouteType)).GroupBy(l => l.Transition).ToList();
                foreach (var rwy in rwyNames)
                {
                    var r = rt.FirstOrDefault(g => Serves(g.Key, rwy, false));
                    var cExplicit = cm.FirstOrDefault(g => Serves(g.Key, rwy, false));
                    var c = cExplicit ?? cm.FirstOrDefault(g => Serves(g.Key, rwy, true));
                    // a common route for every runway serves this one when it has its own transition,
                    // or when the procedure has no runway transitions at all
                    if (r is null && cExplicit is null && !(c is not null && rt.Count == 0)) continue;
                    var seq = kind == "SID"
                        ? (r?.AsEnumerable() ?? []).Concat(c?.AsEnumerable() ?? [])
                        : (c?.AsEnumerable() ?? []).Concat(r?.AsEnumerable() ?? []);
                    var route = new List<string>();
                    foreach (var fx in seq.Select(l => l.FixId))
                        if (fx.Length > 0 && !RunwayFix.IsMatch(fx) && (route.Count == 0 || route[^1] != fx))
                            route.Add(fx);
                    if (route.Count > 0)
                        lines.Add((rwy, proc.Key, $"{kind}:{icao}:{rwy}:{proc.Key}:{string.Join(' ', route)}"));
                }
            }
            outLines.AddRange(lines.OrderBy(x => x.Rwy, StringComparer.Ordinal).ThenBy(x => x.Name, StringComparer.Ordinal).Select(x => x.Text));
        }
        return outLines;
    }

    /// <summary>does a CIFP transition (RW18L, RW18B, ALL, blank) belong to runway rwy ("18L")</summary>
    static bool Serves(string trans, string rwy, bool generic)
    {
        if (trans is "" or "ALL") return generic;
        if (!trans.StartsWith("RW")) return false;
        string t = trans[2..];
        if (t == rwy) return true;
        return t.Length == 3 && t[2] == 'B' && rwy.Length == 3 && rwy[..2] == t[..2];
    }

    static string Opposite(string r)
    {
        if (r.Length < 2 || !int.TryParse(r[..2], out int n)) return "";
        int o = (n + 18 - 1) % 36 + 1;
        string side = r.Length > 2 ? r[2] switch { 'L' => "R", 'R' => "L", var x => x.ToString() } : "";
        return $"{o:00}{side}";
    }

    static string Heading(LatLon from, LatLon to, double magvar)
    {
        int h = (int)Math.Round((Geo.Bearing(from, to) + magvar + 360) % 360);
        if (h == 0) h = 360;
        return h.ToString("000");
    }

    /// <summary>[INFO] magnetic variation (degrees, positive west, as build_es.py writes it)</summary>
    static double MagVar(SectionFile sct)
    {
        var info = sct.Body("[INFO]")?.Where(l => l.Trim().Length > 0).ToList();
        return info is { Count: >= 8 } && double.TryParse(info[7].Trim(), NumberStyles.Float, Inv, out var v) ? v : 0;
    }

    static IEnumerable<LatLon> Coords(string line)
    {
        var t = line.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        for (int i = 0; i + 1 < t.Length; i++)
            if (t[i].Length > 0 && t[i][0] is 'N' or 'S' && Geo.ParseSct(t[i]) is { } lat && Geo.ParseSct(t[i + 1]) is { } lon)
                yield return new LatLon(lat, lon);
    }

    static (long, long) Key(LatLon p) => ((long)Math.Round(p.Lat * 1e5), (long)Math.Round(p.Lon * 1e5));

    static Dictionary<(string, string), LatLon> Index<T>(IEnumerable<T> items, Func<T, (string, string)> key, Func<T, LatLon> pos)
    {
        var d = new Dictionary<(string, string), LatLon>();
        foreach (var x in items) d.TryAdd(key(x), pos(x));
        return d;
    }
}
