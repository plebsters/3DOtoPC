using System;
using System.IO;
using System.Linq;
using System.Text;

namespace TdoLauncher;

// The launcher's "60 fps (experimental)" option: adds or removes a speed-only
// 60 fps section in a game's patches.cfg and turns the game's switch on
// (fps60.cfg), so a game can be tried without editing files. For a game whose
// converter already added a 60 fps patch (Crash 'n Burn, Killing Time, Road
// Rash, BattleSport, Return Fire, Wolfenstein 3D) the tick turns that patch's
// switch on or off. Every game shows the same "60 fps (experimental)" item, off
// until the player turns it on. Some games move by pictures, not time, and
// then play too fast (PO'ed): the first use says so.
static class Fps60
{
    public const string Section = "60 fps (experimental)";

    public enum State { Off, On, BuiltIn }

    static string PatchesPath(Game g) => Path.Combine(g.Folder, "patches.cfg");
    static string SwitchPath(Game g) => Path.Combine(g.Folder, "fps60.cfg");

    // Section names in patches.cfg that have fps60=1.
    static string[] Fps60Sections(string text)
    {
        var names = new System.Collections.Generic.List<string>();
        string? cur = null;
        foreach (var raw in text.Split('\n'))
        {
            var line = raw.Trim();
            if (line.StartsWith('[') && line.EndsWith(']')) { cur = line[1..^1].Trim(); continue; }
            if (cur != null && line.Replace(" ", "") == "fps60=1") names.Add(cur);
        }
        return names.ToArray();
    }

    // Ticked in the launcher: the section is there and, for a game whose
    // converter added the patch, its switch (fps60.cfg) is on.
    public static bool IsOn(Game g) => Get(g) switch
    {
        State.On => true,
        State.BuiltIn => SwitchOn(g),
        _ => false,
    };

    static bool SwitchOn(Game g)
    {
        try { return File.Exists(SwitchPath(g)) && File.ReadAllText(SwitchPath(g)).Replace(" ", "").Contains("fps60=1"); }
        catch { return false; }
    }

    public static State Get(Game g)
    {
        string text = File.Exists(PatchesPath(g)) ? File.ReadAllText(PatchesPath(g)) : "";
        var names = Fps60Sections(text);
        if (names.Any(n => n != Section)) return State.BuiltIn;
        return names.Contains(Section) ? State.On : State.Off;
    }

    // Adds the section and turns the switch on, or removes the section (the
    // switch file stays: it is only read when a 60 fps section exists).
    public static void Set(Game g, bool on)
    {
        // A game whose converter added a 60 fps patch keeps it; ticking only
        // turns its switch on or off, as the pause menu does.
        if (Get(g) == State.BuiltIn)
        {
            File.WriteAllText(SwitchPath(g), (on ? "fps60=1" : "fps60=0") + Environment.NewLine);
            return;
        }
        string path = PatchesPath(g);
        string text = File.Exists(path) ? File.ReadAllText(path) : "";
        text = RemoveSection(text, Section);
        if (on)
        {
            if (text.Length > 0 && !text.EndsWith('\n')) text += Environment.NewLine;
            if (text.Length > 0) text += Environment.NewLine;
            text += $"[{Section}]" + Environment.NewLine +
                    "# added by the launcher: the console runs 6x faster with the pause menu's 60 fps switch;" + Environment.NewLine +
                    "# if the game plays too fast, turn the switch off or untick 60 fps in the launcher" + Environment.NewLine +
                    "fps60=1" + Environment.NewLine + "boost=6" + Environment.NewLine;
            File.WriteAllText(SwitchPath(g), "fps60=1" + Environment.NewLine);
        }
        File.WriteAllText(path, text, new UTF8Encoding(false));
    }

    // Removes one [name] section: its header and every line up to the next header.
    static string RemoveSection(string text, string name)
    {
        var sb = new StringBuilder();
        bool skip = false;
        foreach (var raw in text.Split('\n'))
        {
            var line = raw.TrimEnd('\r').Trim();
            if (line.StartsWith('[') && line.EndsWith(']')) skip = line[1..^1].Trim() == name;
            if (!skip) sb.Append(raw).Append('\n');
        }
        string s = sb.ToString();
        if (s.EndsWith('\n') && !text.EndsWith('\n')) s = s[..^1];
        return s.TrimEnd() + (s.Trim().Length > 0 ? Environment.NewLine : "");
    }
}
