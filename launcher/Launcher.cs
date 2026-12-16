// AMS2 Launcher: picks AMS2's own anti-aliasing, explains the choice, writes it to
// Documents\Automobilista 2\graphicsconfigdx11.xml and starts the game through Steam.
// It also keeps ReShade (and so the abandoned neural rendering add-ons) switched off by
// renaming dxgi.dll to dxgi.dll.off in the game folder.
//
// Rules read from AMS2AVX.exe's options menu: MSAA 0-3, supersampling 0-4, SMAA/FXAA 0-7,
// and turning MSAA on sets SMAA/FXAA and temporal AA to off.
//
// Testing without the real files: --game <dir> --docs <dir> --presets <file>
//   [--apply "<preset>"] [--show "<preset>"] [--shot <png>] (none of these starts the game)
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Windows.Forms;

class Preset
{
    public string Name = "", Why = "";
    public int Msaa, Taa, Post, Ss, Blur;

    public string Save() { return string.Join(";", new[] { Msaa, Taa, Post, Ss, Blur }); }
    public static Preset Load(string name, string s)
    {
        int[] v = s.Split(';').Select(x => { int n; return int.TryParse(x, out n) && n >= 0 ? n : -1; }).ToArray();
        if (v.Length != 5 || v.Contains(-1)) return null;
        return new Preset { Name = name, Msaa = v[0], Taa = v[1], Post = v[2], Ss = v[3], Blur = v[4] };
    }

    public static readonly Preset[] BuiltIn = {
        new Preset { Name = "Start here: MSAA 2, no ghosting", Msaa = 2,
            Why = "Smooths edges inside each single frame, so nothing can smear or ghost. The best fit if you dislike blur in motion." },
        new Preset { Name = "Sharper: MSAA 2 + supersampling 1", Msaa = 2, Ss = 1,
            Why = "As above, plus extra detail in trees, fences and shadows, which MSAA alone helps less. Use it if you have frames to spare." },
        new Preset { Name = "Fastest smooth: temporal AA", Taa = 1,
            Why = "Calms shimmer for little cost by blending in earlier frames. Can look softer or leave faint trails when moving fast." },
        new Preset { Name = "Temporal AA + supersampling 1", Taa = 1, Ss = 1,
            Why = "Supersampling gives temporal AA a more detailed picture to work from, which offsets some of its softness." },
        new Preset { Name = "Crisp: SMAA ultra + supersampling 2", Post = 7, Ss = 2,
            Why = "No ghosting and sharp, but heavy on three screens. Fences may still shimmer more than with MSAA." },
        new Preset { Name = "Your old settings", Post = 3, Ss = 3, Blur = 2,
            Why = "What you ran before: supersampling 3 with post AA 3 and motion blur. About 50 fps at your test spot." },
        new Preset { Name = "No AA (to compare)",
            Why = "Jagged, but the quickest. Useful for seeing what each option really costs." },
    };
}

static class Files
{
    public static string Game = @"C:\Program Files (x86)\Steam\steamapps\common\Automobilista 2";
    public static string Docs = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "Automobilista 2");
    public static string Presets = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "my-presets.ini");
    static string Xml { get { return Path.Combine(Docs, "graphicsconfigdx11.xml"); } }

    // Latin-1 keeps every byte as it was. Swapped in whole, so a failure can't leave half a file.
    static readonly Encoding Raw = Encoding.GetEncoding(28591);
    static void Replace(string path, string text)
    {
        string tmp = path + ".tmp";
        File.WriteAllText(tmp, text, Raw);
        File.Replace(tmp, path, null);
    }
    static Regex Attr(string a) { return new Regex("(?<= " + a + "=\")\\d+(?=\")"); }
    static string Set(string s, string a, int v)
    {
        if (Attr(a).Matches(s).Count != 1) throw new IOException("Didn't find " + a + " in " + Xml);
        return Attr(a).Replace(s, v.ToString());
    }
    static int Get(string s, string a) { Match m = Attr(a).Match(s); return m.Success ? int.Parse(m.Value) : 0; }

    public static bool GameRunning()
    {
        return Process.GetProcessesByName("AMS2AVX").Length + Process.GetProcessesByName("AMS2").Length > 0;
    }

    public static void Apply(Preset p)
    {
        // check everything before changing anything
        string xml = File.ReadAllText(Xml, Raw);
        if (!xml.Contains("</Reflection>")) throw new IOException(Xml + " looks damaged, so nothing was changed.");
        xml = Set(Set(Set(Set(Set(xml, "antialias", p.Msaa), "temporalantialiasenabled", p.Taa), "smaafxaa", p.Post),
            "supersampling", p.Ss), "motionblurLevel", p.Blur);
        string on = Path.Combine(Game, "dxgi.dll"), off = on + ".off";
        if (File.Exists(on) && File.Exists(off))
            throw new IOException("Both dxgi.dll and dxgi.dll.off are in the game folder. Remove the one you don't want, then try again.");
        Replace(Xml, xml);
        if (File.Exists(on)) File.Move(on, off);
    }

    public static Preset Current()
    {
        string x = File.ReadAllText(Xml, Raw);
        return new Preset { Msaa = Get(x, "antialias"), Taa = Get(x, "temporalantialiasenabled"), Post = Get(x, "smaafxaa"),
            Ss = Get(x, "supersampling"), Blur = Get(x, "motionblurLevel") };
    }

    public static List<Preset> LoadMine()
    {
        List<Preset> l = new List<Preset>();
        if (File.Exists(Presets))
            foreach (string line in File.ReadAllLines(Presets, Encoding.UTF8))
            {
                int i = line.LastIndexOf('=');
                Preset p = i > 0 && !line.StartsWith(";") ? Preset.Load(line.Substring(0, i), line.Substring(i + 1)) : null;
                if (p != null) l.Add(p);
            }
        return l;
    }
    public static void SaveMine(IEnumerable<Preset> l)
    {
        List<string> o = new List<string> { "; name=msaa;temporal aa;smaa/fxaa;supersampling;motion blur" };
        o.AddRange(l.Select(p => p.Name + "=" + p.Save()));
        File.WriteAllLines(Presets, o.ToArray(), new UTF8Encoding(false));
    }
}

class MainForm : Form
{
    const int Wrap = 600;
    readonly ComboBox preset = new ComboBox { Width = 350 };
    readonly ComboBox msaa = Drop("Off", "1", "2", "3 (highest)"), taa = Drop("Off", "On"),
        post = Drop("Off", "1 - FXAA low", "2 - FXAA medium", "3 - FXAA high", "4 - SMAA low", "5 - SMAA medium", "6 - SMAA high", "7 - SMAA ultra"),
        ss = Drop("Off", "1", "2", "3", "4 (highest)"), blur = Drop("Off", "1", "2", "3");
    readonly Label why = Text(""), advice = Text(""), status = Text("");
    readonly Button start = new Button { Text = "Start AMS2", AutoSize = true, Padding = new Padding(14, 5, 14, 5), Anchor = AnchorStyles.Right };
    readonly TableLayoutPanel grid = new TableLayoutPanel { AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, ColumnCount = 3, Padding = new Padding(14) };
    readonly Timer timer = new Timer { Interval = 2000 };
    readonly List<Preset> mine = Files.LoadMine();
    bool loading;

    static ComboBox Drop(params string[] items)
    {
        ComboBox c = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = 150 };
        c.Items.AddRange(items); c.SelectedIndex = 0; return c;
    }
    static new Label Text(string t) { return new Label { Text = t, AutoSize = true, MaximumSize = new Size(Wrap, 0), Margin = new Padding(3, 4, 3, 4) }; }
    void Wide(Control c) { grid.Controls.Add(c); grid.SetColumnSpan(c, 3); }
    void Head(string t) { Wide(new Label { Text = t, AutoSize = true, Font = new Font(Font, FontStyle.Bold), Margin = new Padding(3, 12, 3, 4) }); }
    void Row(string label, ComboBox c, string help)
    {
        grid.Controls.Add(new Label { Text = label, AutoSize = true, Margin = new Padding(3, 7, 3, 3) });
        grid.Controls.Add(c);
        grid.Controls.Add(new Label { Text = help, AutoSize = true, MaximumSize = new Size(330, 0), ForeColor = SystemColors.GrayText, Margin = new Padding(8, 7, 3, 7) });
        c.SelectedIndexChanged += delegate { Changed(); };
    }
    IEnumerable<Preset> All { get { return Preset.BuiltIn.Concat(mine); } }

    public MainForm(string show)
    {
        base.Text = "AMS2 Launcher"; Font = new Font("Segoe UI", 10F); AutoScaleMode = AutoScaleMode.Font;
        FormBorderStyle = FormBorderStyle.FixedSingle; MaximizeBox = false; StartPosition = FormStartPosition.CenterScreen;
        AutoSize = true; AutoSizeMode = AutoSizeMode.GrowAndShrink;

        Button save = new Button { Text = "Save", AutoSize = true }, del = new Button { Text = "Delete", AutoSize = true };
        FlowLayoutPanel pr = new FlowLayoutPanel { AutoSize = true, WrapContents = false, Margin = new Padding(0) };
        pr.Controls.AddRange(new Control[] { new Label { Text = "Preset", AutoSize = true, Margin = new Padding(3, 7, 12, 3) }, preset, save, del });
        Wide(pr); Wide(why);
        Head("Settings");
        Row("MSAA", msaa, "Smooths object edges. No blur or ghosting. Good on fences, weaker inside textures and shadows.");
        Row("Temporal AA", taa, "Blends earlier frames. Cheap and calms shimmer, but can soften or trail in motion.");
        Row("SMAA / FXAA", post, "Filters the finished picture. Nearly free. SMAA is sharper, FXAA blurs.");
        Row("Supersampling", ss, "Draws extra pixels, then shrinks them. Improves everything, at by far the highest cost.");
        Row("Motion blur", blur, "Not AA. Off is clearest.");
        Head("About this combination");
        Wide(advice);
        Wide(status); Wide(start);
        Controls.Add(grid); AcceptButton = start;

        Fill();
        preset.SelectedIndexChanged += delegate { if (preset.SelectedIndex >= 0) Show(All.ElementAt(preset.SelectedIndex)); };
        save.Click += delegate { SavePreset(); }; del.Click += delegate { DeletePreset(); };
        start.Click += delegate { Start(); };
        timer.Tick += delegate { Running(); };

        Preset cur = new Preset();
        try { cur = Files.Current(); } catch (Exception e) { status.Text = "Couldn't read the current settings: " + e.Message; }
        int i = All.ToList().FindIndex(p => show != null ? p.Name == show : p.Save() == cur.Save());
        if (i >= 0) preset.SelectedIndex = i;
        else { Show(cur); preset.Text = "Current settings"; why.Text = "The settings AMS2 is using now."; }
        Running(); timer.Start();
    }

    void Fill() { preset.Items.Clear(); foreach (Preset p in All) preset.Items.Add(p.Name); }
    static void Pick(ComboBox c, int v) { while (c.Items.Count <= v) c.Items.Add("" + c.Items.Count); c.SelectedIndex = v; }

    void Show(Preset p)
    {
        loading = true;
        Pick(msaa, p.Msaa); Pick(taa, p.Taa); Pick(post, p.Post); Pick(ss, p.Ss); Pick(blur, p.Blur);
        loading = false;
        why.Text = p.Why == "" ? "Your own preset." : p.Why;
        Changed();
    }
    Preset Read()
    {
        return new Preset { Name = preset.Text.Trim(), Msaa = msaa.SelectedIndex, Taa = taa.SelectedIndex, Post = post.SelectedIndex,
            Ss = ss.SelectedIndex, Blur = blur.SelectedIndex };
    }
    void Changed()
    {
        if (loading) return;
        bool m = msaa.SelectedIndex > 0;
        if (m && (taa.SelectedIndex > 0 || post.SelectedIndex > 0)) { loading = true; taa.SelectedIndex = post.SelectedIndex = 0; loading = false; }
        taa.Enabled = post.Enabled = !m;
        advice.Text = string.Join("\n", Advice(Read()).Select(x => "\u2022 " + x));
    }

    static List<string> Advice(Preset p)
    {
        List<string> a = new List<string>();
        if (p.Msaa > 0) a.Add("AMS2 turns temporal AA and SMAA/FXAA off whenever MSAA is on, so they are locked here. Set MSAA to Off to use them.");
        if (p.Msaa == 3) a.Add("MSAA 3 costs more than 2 for a smaller gain. Try 2 first.");
        if (p.Taa > 0 && p.Post == 0) a.Add("Good: temporal AA already smooths edges, so leave SMAA/FXAA off with it.");
        if (p.Taa > 0 && p.Post > 0) a.Add("These work together, but both smooth the same edges. " + (p.Post < 4 ? "FXAA adds more blur on top: turn it off." : "Try SMAA off first for a sharper picture."));
        if (p.Taa == 0 && p.Post > 0 && p.Post < 4) a.Add("FXAA softens the whole picture. SMAA ultra is usually sharper for a similar cost.");
        if (p.Post > 3 && p.Ss == 0) a.Add("SMAA alone leaves fences and thin wires shimmering. Add supersampling, or use MSAA instead.");
        if (p.Ss > 0) a.Add("Supersampling works with every other option." + (p.Ss > 2 ? " This level is very heavy on three screens: drop it first if you need frames." : " If the frame rate is too low, lower this first."));
        if (p.Ss > 0 && p.Msaa == 0 && p.Taa == 0 && p.Post == 0) a.Add("Adding SMAA ultra costs little and cleans up the edges supersampling leaves.");
        if (p.Blur > 0) a.Add("Motion blur is on, which smears the picture when you move. Turn it off for the clearest view.");
        if (p.Msaa + p.Taa + p.Post + p.Ss == 0) a.Add("Nothing is smoothing edges, so expect jagged lines and shimmer.");
        return a;
    }

    void Running()
    {
        const string msg = "AMS2 is running. Quit it first: these settings are read when the game starts.";
        bool r = Files.GameRunning();
        start.Enabled = !r;
        if (r) status.Text = msg; else if (status.Text == msg) status.Text = "";
    }
    void SavePreset()
    {
        Preset p = Read();
        if (p.Name == "" || p.Name.IndexOf('=') >= 0 || p.Name.StartsWith(";")) { status.Text = "Type a preset name first (without = or a leading ;)."; return; }
        if (Preset.BuiltIn.Any(x => x.Name == p.Name)) { status.Text = "Built-in presets can't be changed. Type a new name, then Save."; return; }
        int i = mine.FindIndex(x => x.Name == p.Name);
        if (i >= 0) mine[i] = p; else { mine.Add(p); i = mine.Count - 1; }
        try { Files.SaveMine(mine); } catch (Exception e) { status.Text = "Couldn't save: " + e.Message; return; }
        Fill(); preset.SelectedIndex = Preset.BuiltIn.Length + i; status.Text = "Saved \"" + p.Name + "\".";
    }
    void DeletePreset()
    {
        int i = mine.FindIndex(x => x.Name == preset.Text.Trim());
        if (i < 0) { status.Text = "Only your own saved presets can be deleted."; return; }
        string n = mine[i].Name;
        if (MessageBox.Show(this, "Delete the preset \"" + n + "\"?", base.Text, MessageBoxButtons.YesNo) != DialogResult.Yes) return;
        mine.RemoveAt(i);
        try { Files.SaveMine(mine); } catch (Exception e) { status.Text = "Couldn't save: " + e.Message; return; }
        Fill(); preset.SelectedIndex = 0; status.Text = "Deleted \"" + n + "\".";
    }
    void Start()
    {
        if (Files.GameRunning()) { Running(); return; }
        try
        {
            Files.Apply(Read());
            Process.Start("steam://rungameid/1066890");
            status.Text = "Settings written. Steam is starting AMS2.";
        }
        catch (Exception e) { status.Text = "AMS2 was not started. " + e.Message; }
    }
}

static class Program
{
    [DllImport("user32")] static extern bool SetProcessDPIAware();

    [STAThread]
    static int Main(string[] a)
    {
        string apply = null, show = null, shot = null;
        for (int i = 0; i + 1 < a.Length; i += 2)
            switch (a[i])
            {
                case "--game": Files.Game = a[i + 1]; break;
                case "--docs": Files.Docs = a[i + 1]; break;
                case "--presets": Files.Presets = a[i + 1]; break;
                case "--apply": apply = a[i + 1]; break;
                case "--show": show = a[i + 1]; break;
                case "--shot": shot = a[i + 1]; break;
            }
        if (apply != null)
        {
            try { Files.Apply(Preset.BuiltIn.Concat(Files.LoadMine()).First(p => p.Name == apply)); return 0; }
            catch (Exception e) { File.WriteAllText(Path.Combine(Files.Docs, "error.txt"), e.Message); return 1; }
        }
        SetProcessDPIAware();
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        MainForm f = new MainForm(show);
        if (shot != null)
            f.Shown += delegate
            {
                Application.DoEvents();
                using (Bitmap b = new Bitmap(f.Width, f.Height)) { f.DrawToBitmap(b, new Rectangle(0, 0, f.Width, f.Height)); b.Save(shot); }
                f.Close();
            };
        Application.Run(f);
        return 0;
    }
}
