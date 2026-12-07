using System.Globalization;
using System.Text.RegularExpressions;

namespace NavUpdate;

public readonly record struct LatLon(double Lat, double Lon);

public static class Geo
{
    static readonly CultureInfo Inv = CultureInfo.InvariantCulture;

    /// <summary>EuroScope sector file coordinate, as build_es.py writes it: N040.04.23.999</summary>
    public static string Dms(double v, char pos, char neg)
    {
        char h = v >= 0 ? pos : neg;
        v = Math.Abs(v);
        int d = (int)v;
        int m = (int)((v - d) * 60);
        double s = Math.Round(((v - d) * 60 - m) * 60, 3);
        if (s >= 60) { s -= 60; m++; }
        if (m >= 60) { m -= 60; d++; }
        return $"{h}{d:000}.{m:00}.{s.ToString("00.000", Inv)}";
    }

    public static string Ll(LatLon p) => $"{Dms(p.Lat, 'N', 'S')} {Dms(p.Lon, 'E', 'W')}";

    static readonly Regex SctCoord = new(@"^([NSEW])(\d{1,3})\.(\d{1,2})\.(\d{1,2}(?:\.\d+)?)$");

    /// <summary>N040.04.23.999 -> 40.0733; null when it is not a coordinate (e.g. a fix name)</summary>
    public static double? ParseSct(string s)
    {
        var m = SctCoord.Match(s);
        if (!m.Success) return null;
        double v = int.Parse(m.Groups[2].Value) + int.Parse(m.Groups[3].Value) / 60.0
                   + double.Parse(m.Groups[4].Value, Inv) / 3600.0;
        return m.Groups[1].Value is "S" or "W" ? -v : v;
    }

    /// <summary>CIFP N40033209 / E116370357 (degrees, minutes, seconds and hundredths)</summary>
    public static double? ParseCifp(string s)
    {
        s = s.Trim();
        if (s.Length < 8) return null;
        char h = s[0];
        int dd = h is 'N' or 'S' ? 2 : 3;
        string t = s[1..];
        if (t.Length != dd + 6 || !t.All(char.IsDigit)) return null;
        double v = int.Parse(t[..dd]) + int.Parse(t.Substring(dd, 2)) / 60.0
                   + int.Parse(t.Substring(dd + 2, 4)) / 100.0 / 3600.0;
        return h is 'S' or 'W' ? -v : v;
    }

    public static double D(string s) => double.Parse(s, Inv);

    /// <summary>true bearing a -> b, degrees</summary>
    public static double Bearing(LatLon a, LatLon b)
    {
        double f1 = a.Lat * Math.PI / 180, f2 = b.Lat * Math.PI / 180, dl = (b.Lon - a.Lon) * Math.PI / 180;
        double y = Math.Sin(dl) * Math.Cos(f2);
        double x = Math.Cos(f1) * Math.Sin(f2) - Math.Sin(f1) * Math.Cos(f2) * Math.Cos(dl);
        return (Math.Atan2(y, x) * 180 / Math.PI + 360) % 360;
    }
}

/// <summary>Area a FIR's navigation data covers (the box of what its sector file lists now)</summary>
public sealed class Box
{
    public double Lat0 = 90, Lat1 = -90, Lon0 = 180, Lon1 = -180;
    public bool Empty => Lat0 > Lat1;

    public void Add(LatLon p)
    {
        Lat0 = Math.Min(Lat0, p.Lat); Lat1 = Math.Max(Lat1, p.Lat);
        Lon0 = Math.Min(Lon0, p.Lon); Lon1 = Math.Max(Lon1, p.Lon);
    }

    public Box Grow(double deg) => new() { Lat0 = Lat0 - deg, Lat1 = Lat1 + deg, Lon0 = Lon0 - deg, Lon1 = Lon1 + deg };

    public bool Contains(LatLon p) => p.Lat >= Lat0 && p.Lat <= Lat1 && p.Lon >= Lon0 && p.Lon <= Lon1;
}
