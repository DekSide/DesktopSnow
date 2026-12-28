using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;

class SliceSprites {
    static bool IsMagentaBg(byte r, byte g, byte b, out float dist) {
        // Pure magenta is (255, 0, 255), with JPEG tolerance
        float dr = 255f - r;
        float dg = g;
        float db = 255f - b;
        dist = (float)Math.Sqrt(dr * dr * 0.6f + dg * dg * 1.4f + db * db * 0.6f);
        // Strong magenta dominance rule protects cool blues, purples, warm reds, and dark outlines
        int rbMin = Math.Min((int)r, (int)b);
        int magExcess = rbMin - (int)g;
        return (dist < 105f && magExcess > 55) || (dist < 72f);
    }

    static Bitmap ExtractQuadrant(Bitmap sheet, int qx, int qy, int outSize) {
        int qw = sheet.Width / 2;
        int qh = sheet.Height / 2;
        int sx = qx * qw + 2;
        int sy = qy * qh + 2;
        int w = qw - 4;
        int h = qh - 4;

        Rectangle srcRect = new Rectangle(sx, sy, w, h);
        Bitmap quad = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        using (Graphics g = Graphics.FromImage(quad)) {
            g.DrawImage(sheet, new Rectangle(0, 0, w, h), srcRect, GraphicsUnit.Pixel);
        }

        BitmapData bd = quad.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadWrite, PixelFormat.Format32bppArgb);
        int stride = bd.Stride;
        byte[] px = new byte[stride * h];
        Marshal.Copy(bd.Scan0, px, 0, px.Length);

        // Edge flood-fill to mark true exterior background pixels
        bool[] bg = new bool[w * h];
        bool[] vis = new bool[w * h];
        Queue<int> q = new Queue<int>(w * 4);

        for (int x = 0; x < w; x++) {
            int i0 = x;
            int i1 = (h - 1) * w + x;
            q.Enqueue(i0); vis[i0] = true;
            q.Enqueue(i1); vis[i1] = true;
        }
        for (int y = 0; y < h; y++) {
            int i0 = y * w;
            int i1 = y * w + (w - 1);
            if (!vis[i0]) { q.Enqueue(i0); vis[i0] = true; }
            if (!vis[i1]) { q.Enqueue(i1); vis[i1] = true; }
        }

        int[] dx = { 1, -1, 0, 0 };
        int[] dy = { 0, 0, 1, -1 };

        while (q.Count > 0) {
            int idx = q.Dequeue();
            int x = idx % w;
            int y = idx / w;
            int o = y * stride + x * 4;
            byte b = px[o], gC = px[o + 1], r = px[o + 2];
            float dist;
            if (IsMagentaBg(r, gC, b, out dist)) {
                bg[idx] = true;
                for (int d = 0; d < 4; d++) {
                    int nx = x + dx[d], ny = y + dy[d];
                    if (nx >= 0 && nx < w && ny >= 0 && ny < h) {
                        int ni = ny * w + nx;
                        if (!vis[ni]) {
                            vis[ni] = true;
                            q.Enqueue(ni);
                        }
                    }
                }
            }
        }

        // Also clear trapped interior pure-magenta pockets (between legs, inside hook/bowls)
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int idx = y * w + x;
                int o = y * stride + x * 4;
                byte b = px[o], gC = px[o + 1], r = px[o + 2];
                if (bg[idx]) {
                    px[o + 3] = 0;
                    px[o] = px[o + 1] = px[o + 2] = 0;
                } else {
                    // Trapped vivid magenta gap check (very strict so purple/pink art stays intact)
                    int rbMin = Math.Min((int)r, (int)b);
                    if (r > 195 && b > 195 && gC < 70 && rbMin - gC > 135) {
                        px[o + 3] = 0;
                        px[o] = px[o + 1] = px[o + 2] = 0;
                        bg[idx] = true;
                    }
                }
            }
        }

        // Anti-aliased magenta fringe despill & soft edge alpha on pixels adjacent to background
        for (int y = 1; y < h - 1; y++) {
            for (int x = 1; x < w - 1; x++) {
                int idx = y * w + x;
                if (bg[idx]) continue;
                bool touchesBg = bg[idx - 1] || bg[idx + 1] || bg[idx - w] || bg[idx + w];
                if (!touchesBg) continue;
                int o = y * stride + x * 4;
                byte b = px[o], gC = px[o + 1], r = px[o + 2];
                int rbMin = Math.Min((int)r, (int)b);
                int excess = rbMin - (int)gC;
                if (excess > 20) {
                    // Soft fade + pull magenta spill down cleanly
                    float keep = 1.0f - Math.Min(1.0f, (excess - 20f) / 130f);
                    byte na = (byte)Math.Max(0, Math.Min(255, (int)(255f * (0.25f + 0.75f * keep))));
                    if (r > gC + 15 && b > gC + 15) {
                        int nr = Math.Min((int)r, (int)gC + 25);
                        int nb = Math.Min((int)b, (int)gC + 25);
                        // Blend slightly toward dark outline tone for crisp sticker edge
                        px[o + 2] = (byte)((nr + 20) / 2);
                        px[o + 1] = (byte)((gC + 20) / 2);
                        px[o]     = (byte)((nb + 26) / 2);
                    }
                    px[o + 3] = na;
                }
            }
        }

        // Second pass despill on 2-px ring around background for smoke/glow fringes
        for (int y = 2; y < h - 2; y++) {
            for (int x = 2; x < w - 2; x++) {
                int idx = y * w + x;
                if (bg[idx]) continue;
                bool nearBg = bg[idx - 2] || bg[idx + 2] || bg[idx - 2 * w] || bg[idx + 2 * w] ||
                              bg[idx - w - 1] || bg[idx - w + 1] || bg[idx + w - 1] || bg[idx + w + 1];
                if (!nearBg) continue;
                int o = y * stride + x * 4;
                byte b = px[o], gC = px[o + 1], r = px[o + 2];
                int rbMin = Math.Min((int)r, (int)b);
                if (rbMin - (int)gC > 50 && r > 140 && b > 140) {
                    int nr = Math.Min((int)r, (int)gC + 35);
                    int nb = Math.Min((int)b, (int)gC + 35);
                    px[o + 2] = (byte)nr;
                    px[o]     = (byte)nb;
                }
            }
        }

        // Find tight bounding box of solid foreground
        int minX = w, minY = h, maxX = -1, maxY = -1;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int o = y * stride + x * 4;
                if (px[o + 3] > 28) {
                    if (x < minX) minX = x;
                    if (y < minY) minY = y;
                    if (x > maxX) maxX = x;
                    if (y > maxY) maxY = y;
                }
            }
        }
        Marshal.Copy(px, 0, bd.Scan0, px.Length);
        quad.UnlockBits(bd);

        if (maxX <= minX || maxY <= minY) {
            quad.Dispose();
            return new Bitmap(outSize, outSize, PixelFormat.Format32bppArgb);
        }

        int bw = maxX - minX + 1;
        int bh = maxY - minY + 1;
        int side = Math.Max(bw, bh);
        int pad = Math.Max(6, (int)(side * 0.05f));
        int box = side + pad * 2;
        int ox = (box - bw) / 2;
        int oy = (box - bh) / 2; // centered nicely

        Bitmap squared = new Bitmap(box, box, PixelFormat.Format32bppArgb);
        using (Graphics g = Graphics.FromImage(squared)) {
            g.Clear(Color.Transparent);
            g.CompositingMode = CompositingMode.SourceCopy;
            g.DrawImage(quad, new Rectangle(ox, oy, bw, bh), new Rectangle(minX, minY, bw, bh), GraphicsUnit.Pixel);
        }
        quad.Dispose();

        Bitmap finalBmp = new Bitmap(outSize, outSize, PixelFormat.Format32bppArgb);
        using (Graphics g = Graphics.FromImage(finalBmp)) {
            g.Clear(Color.Transparent);
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.SmoothingMode = SmoothingMode.HighQuality;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            g.CompositingQuality = CompositingQuality.HighQuality;
            g.DrawImage(squared, new Rectangle(0, 0, outSize, outSize), new Rectangle(0, 0, box, box), GraphicsUnit.Pixel);
        }
        squared.Dispose();
        return finalBmp;
    }

    static int Main(string[] args) {
        if (args.Length < 2) {
            Console.WriteLine("Usage: slice_sprites <outDir> <sheetPath:idx,idx,idx,idx> ...");
            return 1;
        }
        string outDir = args[0];
        Directory.CreateDirectory(outDir);
        int outSize = 128;
        int saved = 0;

        for (int a = 1; a < args.Length; a++) {
            string spec = args[a];
            int sep = spec.LastIndexOf('|');
            if (sep <= 0) continue;
            string path = spec.Substring(0, sep);
            string[] idxs = spec.Substring(sep + 1).Split(',');
            if (!File.Exists(path)) {
                Console.WriteLine("MISSING " + path);
                continue;
            }
            using (Bitmap sheet = new Bitmap(path)) {
                for (int q = 0; q < 4 && q < idxs.Length; q++) {
                    int chibiIdx;
                    if (!int.TryParse(idxs[q].Trim(), out chibiIdx) || chibiIdx < 0) continue;
                    int qx = q % 2;
                    int qy = q / 2;
                    using (Bitmap bmp = ExtractQuadrant(sheet, qx, qy, outSize)) {
                        string outFile = Path.Combine(outDir, string.Format("chibi_{0:D2}.png", chibiIdx));
                        bmp.Save(outFile, ImageFormat.Png);
                        FileInfo fi = new FileInfo(outFile);
                        Console.WriteLine(string.Format("SAVED {0} ({1} B)", outFile, fi.Length));
                        saved++;
                    }
                }
            }
        }
        Console.WriteLine("TOTAL_SAVED=" + saved);
        return saved > 0 ? 0 : 1;
    }
}
