/* The MUSIC folder: tags, lengths, order, what is written for the menu disc. Made of MP3 frames without a sound in them. */
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using GDMENUCardManager.Core.Audio;

static class MusicTests
{
    // `n` frames of 128 kbit/s, 44.1 kHz: 417 bytes and 1152 samples each
    static byte[] Frames(int n, byte fill = 0)
    {
        var b = new byte[417 * n];
        for (int i = 0; i < n; i++)
        {
            b[417 * i] = 0xFF; b[417 * i + 1] = 0xFB; b[417 * i + 2] = 0x90;
            for (int k = 4; k < 417; k++)
                b[417 * i + k] = fill;
        }
        return b;
    }

    static byte[] Id3(params (string id, byte[] body)[] frames)
    {
        var all = frames.SelectMany(f => Encoding.ASCII.GetBytes(f.id)
            .Concat(new[] { (byte)(f.body.Length >> 24), (byte)(f.body.Length >> 16), (byte)(f.body.Length >> 8), (byte)f.body.Length, (byte)0, (byte)0 }).Concat(f.body)).ToArray();
        int n = all.Length + 20; // padding
        return Encoding.ASCII.GetBytes("ID3").Concat(new byte[] { 3, 0, 0, (byte)(n >> 21 & 127), (byte)(n >> 14 & 127), (byte)(n >> 7 & 127), (byte)(n & 127) })
            .Concat(all).Concat(new byte[20]).ToArray();
    }

    static byte[] Utf16(string s) => new byte[] { 1, 0xFF, 0xFE }.Concat(Encoding.Unicode.GetBytes(s)).ToArray();
    static byte[] Latin(string s) => new byte[] { 0 }.Concat(Encoding.Latin1.GetBytes(s)).ToArray();

    public static void Run(Action<bool, string> check)
    {
        var root = Path.Combine(Path.GetTempPath(), "musictest_" + Guid.NewGuid().ToString("N"));
        var music = Path.Combine(root, "Music");
        var data = Path.Combine(root, "data");
        Directory.CreateDirectory(Path.Combine(music, "Driving", "Night"));
        Directory.CreateDirectory(data);
        try
        {
            check(MusicFolder.Find(root) == music, "the folder in any case");
            check(MusicFolder.Build(music, data).Songs.Count == 0 && !Directory.Exists(Path.Combine(data, "MUSIC")), "no songs: nothing written");

            var cover = new byte[100000];
            for (int i = 0; i < cover.Length; i++)
                cover[i] = (byte)(i % 4 == 0 ? 0xFF : i % 4 == 1 ? 0xFB : 0x90); // looks like frames
            File.WriteAllBytes(Path.Combine(music, "b.mp3"), Id3(("TIT2", Utf16("Caf\u00e9 \u2013 Na\u00efve")), ("APIC", cover), ("TPE1", Latin("Bj\u00f6rk"))).Concat(Frames(100, 1)).ToArray());
            var v1 = new byte[128];
            Encoding.ASCII.GetBytes("TAGOld Title").CopyTo(v1, 0);
            Encoding.ASCII.GetBytes("Old Artist").CopyTo(v1, 33);
            File.WriteAllBytes(Path.Combine(music, "a.MP3"), Frames(200, 2).Concat(v1).ToArray());
            File.WriteAllBytes(Path.Combine(music, "._a.mp3"), new byte[4096]);
            File.WriteAllBytes(Path.Combine(music, "not music.mp3"), new byte[300000]);
            File.WriteAllBytes(Path.Combine(music, "Driving", "01 - Some One - Zulu.mp3"), Frames(50, 3));
            File.WriteAllBytes(Path.Combine(music, "Driving", "02 - Alpha.mp3"), Frames(50, 1).Concat(Frames(50, 1)).ToArray()); // the same sound as b.mp3
            File.WriteAllBytes(Path.Combine(music, "Driving", "Night", "x.mp3"), Id3(("TIT2", Latin("Second")), ("TRCK", Latin("2/9"))).Concat(Frames(40, 5)).ToArray());
            File.WriteAllBytes(Path.Combine(music, "Driving", "Night", "y.mp3"), Id3(("TIT2", Latin("First")), ("TRCK", Latin("1"))).Concat(Frames(40, 6)).ToArray());

            var r = MusicFolder.Build(music, data);
            var lines = File.ReadAllText(Path.Combine(data, "MUSIC", "MUSIC.LST")).TrimEnd('\n').Split('\n').Skip(1).Select(l => l.Split('\t')).ToList();
            check(r.Skipped.SequenceEqual(new[] { "not music.mp3" }), "a file that is not music is left out: " + string.Join(", ", r.Skipped));
            check(string.Join("|", lines.Select(l => l[4])) == "Old Title|Cafe - Naive|Zulu|Alpha|First|Second", "titles and order: " + string.Join("|", lines.Select(l => l[4])));
            check(string.Join("|", lines.Select(l => l[2])) == "||Driving|Driving|Driving - Night|Driving - Night", "folders");
            check(string.Join("|", lines.Select(l => l[3])) == "Old Artist|Bjork|Some One|||", "artists");
            check(lines[0][1] == "5" && lines[1][1] == "3", "seconds");
            check(lines[1][0] == lines[3][0] && Directory.GetFiles(Path.Combine(data, "MUSIC")).Length == 6, "the same song twice is one file");
            check(File.ReadAllBytes(Path.Combine(data, "MUSIC", lines[0][0])).SequenceEqual(Frames(200, 2)) && File.ReadAllBytes(Path.Combine(data, "MUSIC", lines[1][0])).SequenceEqual(Frames(100, 1)),
                "only the sound is on the disc");
            check(lines.All(l => l[0].Length == 12 && l[0].EndsWith(".MP3") && l.Length == 5), "names for the disc");
            check(MusicFolder.Size(music) > 100000 && MusicFolder.Size(null) == 0, "size");

            using (var big = File.Create(Path.Combine(data, "BOX.DAT")))
                big.SetLength(MusicFolder.MaxDiscBytes - 1000);
            bool threw = false;
            try { MusicFolder.Build(music, data); }
            catch (InvalidDataException e) { threw = e.Message.Contains("room"); }
            check(threw, "too much for the disc");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }
}
