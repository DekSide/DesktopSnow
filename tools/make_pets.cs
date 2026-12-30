using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;

class MakePets {
    static readonly Color Ink = Color.FromArgb(255, 28, 28, 36);
    static readonly Color Blush = Color.FromArgb(145, 255, 130, 148);
    static readonly Color BlushWarm = Color.FromArgb(135, 255, 150, 118);

    static GraphicsPath RoundRect(float x, float y, float w, float h, float r) {
        GraphicsPath p = new GraphicsPath();
        float d = r * 2f;
        if (d > w) d = w;
        if (d > h) d = h;
        p.AddArc(x, y, d, d, 180, 90);
        p.AddArc(x + w - d, y, d, d, 270, 90);
        p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
        p.AddArc(x, y + h - d, d, d, 90, 90);
        p.CloseFigure();
        return p;
    }

    static void FillOutlined(Graphics g, GraphicsPath p, Brush fill, float inkW) {
        using (Pen pen = new Pen(Ink, inkW)) {
            pen.LineJoin = LineJoin.Round;
            pen.StartCap = LineCap.Round;
            pen.EndCap = LineCap.Round;
            g.FillPath(fill, p);
            g.DrawPath(pen, p);
        }
    }

    static void FillEl(Graphics g, float cx, float cy, float rx, float ry, Color top, Color bot, float inkW) {
        RectangleF r = new RectangleF(cx - rx, cy - ry, rx * 2, ry * 2);
        using (LinearGradientBrush b = new LinearGradientBrush(r, top, bot, LinearGradientMode.Vertical)) {
            g.FillEllipse(b, r);
        }
        if (inkW > 0f) {
            using (Pen p = new Pen(Ink, inkW)) {
                g.DrawEllipse(p, r);
            }
        }
    }

    static void FillFlatEl(Graphics g, float cx, float cy, float rx, float ry, Color c, float inkW = 0f) {
        RectangleF r = new RectangleF(cx - rx, cy - ry, rx * 2, ry * 2);
        using (SolidBrush b = new SolidBrush(c)) g.FillEllipse(b, r);
        if (inkW > 0f) {
            using (Pen p = new Pen(Ink, inkW)) g.DrawEllipse(p, r);
        }
    }

    static void DrawEye(Graphics g, float cx, float cy, float rx, float ry, Color iris, bool gold = false) {
        FillFlatEl(g, cx, cy, rx, ry, Ink);
        if (gold) {
            FillFlatEl(g, cx, cy + ry * 0.08f, rx * 0.72f, ry * 0.72f, iris);
            FillFlatEl(g, cx, cy + ry * 0.05f, rx * 0.36f, ry * 0.56f, Ink);
        } else if (iris != Ink) {
            FillFlatEl(g, cx, cy + ry * 0.14f, rx * 0.72f, ry * 0.62f, iris);
            FillFlatEl(g, cx, cy + ry * 0.06f, rx * 0.42f, ry * 0.42f, Ink);
        }
        FillFlatEl(g, cx - rx * 0.28f, cy - ry * 0.30f, rx * 0.34f, ry * 0.30f, Color.White);
        FillFlatEl(g, cx + rx * 0.28f, cy + ry * 0.28f, rx * 0.16f, ry * 0.14f, Color.FromArgb(220, 255, 255, 255));
    }

    static void DrawSmile(Graphics g, float cx, float cy, float w, float inkW, bool cat = true) {
        using (Pen p = new Pen(Ink, inkW)) {
            p.StartCap = LineCap.Round;
            p.EndCap = LineCap.Round;
            p.LineJoin = LineJoin.Round;
            if (cat) {
                g.DrawArc(p, cx - w, cy - w * 0.55f, w, w * 0.9f, 15, 155);
                g.DrawArc(p, cx, cy - w * 0.55f, w, w * 0.9f, 10, 155);
            } else {
                g.DrawArc(p, cx - w, cy - w * 0.5f, w * 2, w * 0.9f, 15, 150);
            }
        }
    }

    static void DrawEarTri(Graphics g, PointF a, PointF b, PointF c, Color outer, Color inner, float inkW) {
        using (GraphicsPath p = new GraphicsPath()) {
            p.AddPolygon(new[] { a, b, c });
            using (GraphicsPath rp = new GraphicsPath()) {
                // Smooth rounded ear via curve
                rp.AddClosedCurve(new[] { a, b, c }, 0.35f);
                using (SolidBrush br = new SolidBrush(outer)) FillOutlined(g, rp, br, inkW);
            }
        }
        if (inner.A > 0) {
            PointF mid = new PointF((a.X + b.X + c.X) / 3f, (a.Y + b.Y + c.Y) / 3f);
            PointF ia = new PointF(a.X + (mid.X - a.X) * 0.38f, a.Y + (mid.Y - a.Y) * 0.38f);
            PointF ib = new PointF(b.X + (mid.X - b.X) * 0.38f, b.Y + (mid.Y - b.Y) * 0.38f);
            PointF ic = new PointF(c.X + (mid.X - c.X) * 0.38f, c.Y + (mid.Y - c.Y) * 0.38f);
            using (GraphicsPath ip = new GraphicsPath()) {
                ip.AddClosedCurve(new[] { ia, ib, ic }, 0.35f);
                using (SolidBrush br = new SolidBrush(inner)) g.FillPath(br, ip);
            }
        }
    }

    static void DrawGloss(Graphics g, float cx, float cy, float rx, float ry, float ang = -24f) {
        GraphicsState st = g.Save();
        g.TranslateTransform(cx, cy);
        g.RotateTransform(ang);
        FillFlatEl(g, 0, 0, rx, ry, Color.FromArgb(65, 255, 255, 255));
        g.Restore(st);
    }

    static void DrawPet(Graphics g, int petIdx) {
        float ink = 15f;
        switch (petIdx) {
        case 0: // Shiba Inu
            FillEl(g, 372, 340, 56, 56, Color.FromArgb(255, 240, 178, 86), Color.FromArgb(255, 214, 132, 48), ink);
            FillEl(g, 376, 336, 26, 26, Color.FromArgb(255, 255, 244, 218), Color.FromArgb(255, 242, 224, 190), 0);
            FillEl(g, 256, 368, 108, 92, Color.FromArgb(255, 242, 178, 88), Color.FromArgb(255, 216, 134, 48), ink);
            FillEl(g, 256, 386, 68, 66, Color.FromArgb(255, 255, 247, 228), Color.FromArgb(255, 244, 228, 198), 0);
            // Red bandana
            using (GraphicsPath bd = new GraphicsPath()) {
                bd.AddPolygon(new[] { new PointF(176, 304), new PointF(336, 304), new PointF(256, 384) });
                using (LinearGradientBrush bb = new LinearGradientBrush(new PointF(256, 304), new PointF(256, 384), Color.FromArgb(255, 236, 78, 72), Color.FromArgb(255, 182, 42, 44)))
                    FillOutlined(g, bd, bb, 12f);
            }
            DrawEarTri(g, new PointF(132, 200), new PointF(140, 74), new PointF(236, 136), Color.FromArgb(255, 232, 158, 68), Color.FromArgb(255, 255, 220, 202), ink);
            DrawEarTri(g, new PointF(380, 200), new PointF(372, 74), new PointF(276, 136), Color.FromArgb(255, 232, 158, 68), Color.FromArgb(255, 255, 220, 202), ink);
            FillEl(g, 256, 224, 146, 122, Color.FromArgb(255, 248, 186, 94), Color.FromArgb(255, 222, 138, 52), ink);
            FillFlatEl(g, 256, 266, 114, 72, Color.FromArgb(255, 255, 246, 226));
            FillFlatEl(g, 204, 174, 20, 12, Color.FromArgb(255, 255, 244, 218));
            FillFlatEl(g, 308, 174, 20, 12, Color.FromArgb(255, 255, 244, 218));
            FillFlatEl(g, 168, 256, 26, 16, BlushWarm);
            FillFlatEl(g, 344, 256, 26, 16, BlushWarm);
            DrawEye(g, 198, 218, 24, 26, Color.FromArgb(255, 68, 42, 28));
            DrawEye(g, 314, 218, 24, 26, Color.FromArgb(255, 68, 42, 28));
            FillFlatEl(g, 256, 248, 18, 13, Ink);
            DrawSmile(g, 256, 272, 24, 9f, true);
            FillEl(g, 204, 442, 34, 24, Color.FromArgb(255, 255, 246, 226), Color.FromArgb(255, 232, 210, 176), 12f);
            FillEl(g, 308, 442, 34, 24, Color.FromArgb(255, 255, 246, 226), Color.FromArgb(255, 232, 210, 176), 12f);
            DrawGloss(g, 202, 146, 46, 22);
            break;

        case 1: // Ginger Tabby Cat
            FillEl(g, 382, 356, 56, 30, Color.FromArgb(255, 242, 152, 68), Color.FromArgb(255, 210, 114, 38), ink);
            FillEl(g, 256, 372, 112, 92, Color.FromArgb(255, 248, 162, 76), Color.FromArgb(255, 214, 118, 42), ink);
            FillEl(g, 256, 392, 64, 62, Color.FromArgb(255, 255, 240, 214), Color.FromArgb(255, 244, 220, 184), 0);
            DrawEarTri(g, new PointF(132, 202), new PointF(142, 76), new PointF(232, 142), Color.FromArgb(255, 242, 152, 68), Color.FromArgb(255, 255, 198, 196), ink);
            DrawEarTri(g, new PointF(380, 202), new PointF(370, 76), new PointF(280, 142), Color.FromArgb(255, 242, 152, 68), Color.FromArgb(255, 255, 198, 196), ink);
            FillEl(g, 256, 224, 148, 120, Color.FromArgb(255, 252, 174, 88), Color.FromArgb(255, 218, 122, 42), ink);
            // Forehead stripes
            using (Pen sp = new Pen(Color.FromArgb(255, 186, 88, 28), 16f)) {
                sp.StartCap = LineCap.Round; sp.EndCap = LineCap.Round;
                g.DrawLine(sp, 256, 124, 256, 162);
                g.DrawLine(sp, 222, 134, 232, 162);
                g.DrawLine(sp, 290, 134, 280, 162);
            }
            FillFlatEl(g, 256, 268, 72, 44, Color.FromArgb(255, 255, 242, 218));
            FillFlatEl(g, 166, 256, 26, 16, Blush);
            FillFlatEl(g, 346, 256, 26, 16, Blush);
            DrawEye(g, 196, 218, 27, 29, Color.FromArgb(255, 62, 206, 128), true);
            DrawEye(g, 316, 218, 27, 29, Color.FromArgb(255, 62, 206, 128), true);
            FillFlatEl(g, 256, 250, 15, 11, Color.FromArgb(255, 255, 142, 148));
            DrawSmile(g, 256, 272, 22, 8.5f, true);
            DrawGloss(g, 198, 144, 44, 20);
            break;

        case 2: // Corgi
            FillEl(g, 256, 376, 116, 88, Color.FromArgb(255, 238, 162, 72), Color.FromArgb(255, 204, 122, 44), ink);
            FillEl(g, 256, 390, 74, 70, Color.FromArgb(255, 255, 250, 238), Color.FromArgb(255, 242, 230, 208), 0);
            // Big corgi ears
            GraphicsState cs = g.Save();
            g.TranslateTransform(144, 148); g.RotateTransform(-26f);
            FillEl(g, 0, 0, 48, 86, Color.FromArgb(255, 236, 154, 64), Color.FromArgb(255, 204, 118, 42), ink);
            FillFlatEl(g, 0, 6, 26, 56, Color.FromArgb(255, 255, 202, 196));
            g.Restore(cs);
            cs = g.Save();
            g.TranslateTransform(368, 148); g.RotateTransform(26f);
            FillEl(g, 0, 0, 48, 86, Color.FromArgb(255, 236, 154, 64), Color.FromArgb(255, 204, 118, 42), ink);
            FillFlatEl(g, 0, 6, 26, 56, Color.FromArgb(255, 255, 202, 196));
            g.Restore(cs);
            FillEl(g, 256, 242, 144, 114, Color.FromArgb(255, 246, 174, 82), Color.FromArgb(255, 212, 128, 46), ink);
            // White corgi blaze + muzzle
            FillFlatEl(g, 256, 214, 34, 82, Color.FromArgb(255, 255, 250, 238));
            FillFlatEl(g, 256, 286, 108, 62, Color.FromArgb(255, 255, 250, 238));
            FillFlatEl(g, 172, 272, 24, 14, BlushWarm);
            FillFlatEl(g, 340, 272, 24, 14, BlushWarm);
            DrawEye(g, 196, 234, 24, 25, Color.FromArgb(255, 76, 48, 28));
            DrawEye(g, 316, 234, 24, 25, Color.FromArgb(255, 76, 48, 28));
            FillFlatEl(g, 256, 266, 19, 14, Ink);
            // Cute happy tongue
            FillEl(g, 256, 306, 18, 20, Color.FromArgb(255, 255, 118, 134), Color.FromArgb(255, 230, 82, 102), 8f);
            DrawSmile(g, 256, 290, 26, 9f, true);
            FillEl(g, 204, 446, 34, 22, Color.FromArgb(255, 255, 250, 238), Color.FromArgb(255, 230, 214, 188), 12f);
            FillEl(g, 308, 446, 34, 22, Color.FromArgb(255, 255, 250, 238), Color.FromArgb(255, 230, 214, 188), 12f);
            break;

        case 3: // Black Cat with golden eyes & bell collar
            FillEl(g, 378, 348, 56, 26, Color.FromArgb(255, 58, 60, 74), Color.FromArgb(255, 32, 34, 44), ink);
            FillEl(g, 256, 372, 106, 92, Color.FromArgb(255, 62, 64, 78), Color.FromArgb(255, 34, 36, 46), ink);
            DrawEarTri(g, new PointF(132, 200), new PointF(142, 74), new PointF(234, 140), Color.FromArgb(255, 58, 60, 74), Color.FromArgb(255, 142, 92, 112), ink);
            DrawEarTri(g, new PointF(380, 200), new PointF(370, 74), new PointF(278, 140), Color.FromArgb(255, 58, 60, 74), Color.FromArgb(255, 142, 92, 112), ink);
            // Red collar + gold bell
            using (GraphicsPath cl = RoundRect(174, 314, 164, 32, 16)) {
                using (SolidBrush br = new SolidBrush(Color.FromArgb(255, 226, 66, 72))) FillOutlined(g, cl, br, 10f);
            }
            FillEl(g, 256, 348, 22, 22, Color.FromArgb(255, 255, 218, 72), Color.FromArgb(255, 222, 164, 28), 10f);
            FillEl(g, 256, 224, 146, 118, Color.FromArgb(255, 66, 68, 84), Color.FromArgb(255, 36, 38, 48), ink);
            DrawEye(g, 196, 218, 30, 32, Color.FromArgb(255, 255, 208, 62), true);
            DrawEye(g, 316, 218, 30, 32, Color.FromArgb(255, 255, 208, 62), true);
            FillFlatEl(g, 256, 254, 13, 10, Color.FromArgb(255, 232, 138, 152));
            DrawGloss(g, 198, 142, 48, 20);
            break;

        case 4: // Red Panda
            FillEl(g, 380, 354, 62, 34, Color.FromArgb(255, 218, 92, 46), Color.FromArgb(255, 168, 62, 28), ink);
            FillFlatEl(g, 392, 354, 18, 30, Color.FromArgb(255, 255, 236, 208));
            FillEl(g, 256, 376, 108, 88, Color.FromArgb(255, 92, 48, 34), Color.FromArgb(255, 58, 30, 22), ink);
            FillEl(g, 144, 128, 48, 46, Color.FromArgb(255, 218, 92, 46), Color.FromArgb(255, 174, 62, 28), ink);
            FillFlatEl(g, 144, 128, 28, 28, Color.FromArgb(255, 255, 244, 228));
            FillEl(g, 368, 128, 48, 46, Color.FromArgb(255, 218, 92, 46), Color.FromArgb(255, 174, 62, 28), ink);
            FillFlatEl(g, 368, 128, 28, 28, Color.FromArgb(255, 255, 244, 228));
            FillEl(g, 256, 228, 148, 122, Color.FromArgb(255, 234, 106, 52), Color.FromArgb(255, 182, 68, 30), ink);
            FillFlatEl(g, 198, 260, 44, 34, Color.FromArgb(255, 255, 244, 228));
            FillFlatEl(g, 314, 260, 44, 34, Color.FromArgb(255, 255, 244, 228));
            FillFlatEl(g, 256, 272, 58, 42, Color.FromArgb(255, 255, 244, 228));
            FillFlatEl(g, 200, 178, 24, 16, Color.FromArgb(255, 255, 244, 228));
            FillFlatEl(g, 312, 178, 24, 16, Color.FromArgb(255, 255, 244, 228));
            DrawEye(g, 198, 224, 24, 26, Color.FromArgb(255, 62, 34, 22));
            DrawEye(g, 314, 224, 24, 26, Color.FromArgb(255, 62, 34, 22));
            FillFlatEl(g, 256, 256, 17, 13, Ink);
            DrawSmile(g, 256, 278, 22, 8.5f, true);
            break;

        case 5: // Capybara with yuzu tangerine
            FillEl(g, 256, 368, 128, 96, Color.FromArgb(255, 192, 138, 86), Color.FromArgb(255, 146, 98, 56), ink);
            FillEl(g, 152, 166, 32, 28, Color.FromArgb(255, 162, 110, 66), Color.FromArgb(255, 126, 82, 46), ink);
            FillEl(g, 360, 166, 32, 28, Color.FromArgb(255, 162, 110, 66), Color.FromArgb(255, 126, 82, 46), ink);
            FillEl(g, 256, 248, 144, 112, Color.FromArgb(255, 202, 148, 94), Color.FromArgb(255, 156, 108, 62), ink);
            FillEl(g, 256, 274, 88, 56, Color.FromArgb(255, 148, 100, 62), Color.FromArgb(255, 116, 74, 42), 0);
            // Zen closed smiling eyes
            using (Pen ep = new Pen(Ink, 11f)) {
                ep.StartCap = LineCap.Round; ep.EndCap = LineCap.Round;
                g.DrawLine(ep, 174, 228, 214, 232);
                g.DrawLine(ep, 298, 232, 338, 228);
            }
            FillFlatEl(g, 166, 260, 26, 16, BlushWarm);
            FillFlatEl(g, 346, 260, 26, 16, BlushWarm);
            FillFlatEl(g, 234, 256, 9, 12, Ink);
            FillFlatEl(g, 278, 256, 9, 12, Ink);
            DrawSmile(g, 256, 286, 22, 8f, true);
            // Bright orange yuzu fruit on head!
            FillEl(g, 256, 112, 42, 34, Color.FromArgb(255, 255, 174, 42), Color.FromArgb(255, 234, 118, 22), ink * 0.85f);
            FillEl(g, 276, 76, 20, 11, Color.FromArgb(255, 86, 198, 72), Color.FromArgb(255, 48, 148, 46), 8f);
            DrawGloss(g, 240, 100, 16, 9);
            break;

        case 6: // Axolotl (peach-cream + warm coral gills!)
            Color gillC = Color.FromArgb(255, 244, 106, 92);
            for (int side = -1; side <= 1; side += 2) {
                for (int gi = -1; gi <= 1; gi++) {
                    GraphicsState gs = g.Save();
                    g.TranslateTransform(256 + side * 144, 218 + gi * 38);
                    g.RotateTransform(side * (gi * 24f));
                    FillEl(g, side * 24, 0, 42, 16, gillC, Color.FromArgb(255, 208, 68, 64), 10f);
                    g.Restore(gs);
                }
            }
            FillEl(g, 256, 378, 96, 82, Color.FromArgb(255, 255, 236, 230), Color.FromArgb(255, 244, 204, 196), ink);
            FillEl(g, 256, 226, 142, 118, Color.FromArgb(255, 255, 242, 236), Color.FromArgb(255, 248, 208, 200), ink);
            FillFlatEl(g, 168, 252, 28, 18, Color.FromArgb(145, 255, 134, 118));
            FillFlatEl(g, 344, 252, 28, 18, Color.FromArgb(145, 255, 134, 118));
            DrawEye(g, 194, 222, 22, 24, Ink);
            DrawEye(g, 318, 222, 22, 24, Ink);
            DrawSmile(g, 256, 254, 46, 9.5f, false);
            DrawGloss(g, 204, 148, 44, 20);
            break;

        case 7: // Hedgehog
            // Spiky cozy brown quill aura
            using (GraphicsPath qp = new GraphicsPath()) {
                int spikes = 16;
                PointF[] pts = new PointF[spikes * 2];
                for (int i = 0; i < spikes * 2; i++) {
                    double ang = Math.PI + (Math.PI * i) / (spikes * 2 - 1);
                    float r = (i % 2 == 0) ? 196f : 162f;
                    pts[i] = new PointF(256 + (float)Math.Cos(ang) * r, 278 + (float)Math.Sin(ang) * r);
                }
                qp.AddLines(pts);
                qp.AddLine(pts[pts.Length - 1], new PointF(404, 384));
                qp.AddLine(new PointF(404, 384), new PointF(108, 384));
                qp.CloseFigure();
                using (LinearGradientBrush qb = new LinearGradientBrush(new PointF(256, 90), new PointF(256, 380), Color.FromArgb(255, 148, 102, 72), Color.FromArgb(255, 92, 58, 38)))
                    FillOutlined(g, qp, qb, ink);
            }
            FillEl(g, 256, 316, 132, 134, Color.FromArgb(255, 255, 238, 212), Color.FromArgb(255, 232, 204, 170), ink);
            FillEl(g, 154, 218, 28, 28, Color.FromArgb(255, 234, 198, 162), Color.FromArgb(255, 196, 152, 118), 10f);
            FillEl(g, 358, 218, 28, 28, Color.FromArgb(255, 234, 198, 162), Color.FromArgb(255, 196, 152, 118), 10f);
            FillFlatEl(g, 178, 294, 26, 16, BlushWarm);
            FillFlatEl(g, 334, 294, 26, 16, BlushWarm);
            DrawEye(g, 204, 266, 22, 24, Ink);
            DrawEye(g, 308, 266, 22, 24, Ink);
            FillFlatEl(g, 256, 292, 18, 14, Ink);
            DrawSmile(g, 256, 314, 22, 8.5f, true);
            break;

        case 8: // Penguin with yellow scarf
            FillEl(g, 132, 332, 42, 78, Color.FromArgb(255, 58, 92, 142), Color.FromArgb(255, 36, 58, 96), ink);
            FillEl(g, 380, 332, 42, 78, Color.FromArgb(255, 58, 92, 142), Color.FromArgb(255, 36, 58, 96), ink);
            FillEl(g, 206, 446, 42, 22, Color.FromArgb(255, 255, 184, 52), Color.FromArgb(255, 226, 136, 24), ink * 0.85f);
            FillEl(g, 306, 446, 42, 22, Color.FromArgb(255, 255, 184, 52), Color.FromArgb(255, 226, 136, 24), ink * 0.85f);
            FillEl(g, 256, 276, 142, 166, Color.FromArgb(255, 68, 106, 162), Color.FromArgb(255, 36, 62, 108), ink);
            FillEl(g, 256, 310, 102, 122, Color.FromArgb(255, 255, 255, 255), Color.FromArgb(255, 230, 238, 250), 0);
            // Yellow scarf
            using (GraphicsPath sc = RoundRect(138, 286, 236, 46, 22)) {
                using (LinearGradientBrush sb = new LinearGradientBrush(new PointF(256, 286), new PointF(256, 332), Color.FromArgb(255, 255, 226, 72), Color.FromArgb(255, 242, 178, 32)))
                    FillOutlined(g, sc, sb, 11f);
            }
            using (GraphicsPath tail = RoundRect(298, 312, 42, 86, 16)) {
                using (SolidBrush sb = new SolidBrush(Color.FromArgb(255, 248, 206, 48))) FillOutlined(g, tail, sb, 10f);
            }
            FillFlatEl(g, 182, 238, 24, 15, Blush);
            FillFlatEl(g, 330, 238, 24, 15, Blush);
            DrawEye(g, 202, 210, 24, 26, Ink);
            DrawEye(g, 310, 210, 24, 26, Ink);
            FillEl(g, 256, 234, 30, 18, Color.FromArgb(255, 255, 198, 62), Color.FromArgb(255, 234, 142, 24), 10f);
            DrawGloss(g, 202, 148, 44, 18);
            break;

        case 9: // Snowy Owl
            FillEl(g, 134, 326, 46, 86, Color.FromArgb(255, 236, 228, 212), Color.FromArgb(255, 198, 186, 166), ink);
            FillEl(g, 378, 326, 46, 86, Color.FromArgb(255, 236, 228, 212), Color.FromArgb(255, 198, 186, 166), ink);
            FillEl(g, 256, 276, 146, 164, Color.FromArgb(255, 255, 250, 240), Color.FromArgb(255, 226, 216, 198), ink);
            DrawEarTri(g, new PointF(142, 162), new PointF(142, 92), new PointF(206, 132), Color.FromArgb(255, 244, 236, 220), Color.Transparent, ink);
            DrawEarTri(g, new PointF(370, 162), new PointF(370, 92), new PointF(306, 132), Color.FromArgb(255, 244, 236, 220), Color.Transparent, ink);
            FillFlatEl(g, 202, 222, 54, 52, Color.FromArgb(255, 255, 255, 255));
            FillFlatEl(g, 310, 222, 54, 52, Color.FromArgb(255, 255, 255, 255));
            DrawEye(g, 202, 222, 30, 32, Color.FromArgb(255, 255, 196, 48), true);
            DrawEye(g, 310, 222, 30, 32, Color.FromArgb(255, 255, 196, 48), true);
            FillEl(g, 256, 256, 20, 18, Color.FromArgb(255, 255, 178, 48), Color.FromArgb(255, 226, 128, 24), 10f);
            // Cute feather speckles on belly
            using (Pen fp = new Pen(Color.FromArgb(255, 192, 176, 152), 9f)) {
                fp.StartCap = LineCap.Round; fp.EndCap = LineCap.Round;
                g.DrawArc(fp, 214, 330, 28, 22, 20, 140);
                g.DrawArc(fp, 270, 330, 28, 22, 20, 140);
                g.DrawArc(fp, 242, 368, 28, 22, 20, 140);
            }
            break;

        case 10: // White Bunny
            GraphicsState bs = g.Save();
            g.TranslateTransform(188, 126); g.RotateTransform(-14f);
            FillEl(g, 0, 0, 38, 102, Color.FromArgb(255, 255, 255, 255), Color.FromArgb(255, 232, 236, 246), ink);
            FillFlatEl(g, 0, 8, 20, 66, Color.FromArgb(255, 255, 196, 202));
            g.Restore(bs);
            bs = g.Save();
            g.TranslateTransform(324, 126); g.RotateTransform(14f);
            FillEl(g, 0, 0, 38, 102, Color.FromArgb(255, 255, 255, 255), Color.FromArgb(255, 232, 236, 246), ink);
            FillFlatEl(g, 0, 8, 20, 66, Color.FromArgb(255, 255, 196, 202));
            g.Restore(bs);
            FillEl(g, 256, 378, 102, 86, Color.FromArgb(255, 255, 255, 255), Color.FromArgb(255, 230, 234, 246), ink);
            FillEl(g, 256, 260, 138, 114, Color.FromArgb(255, 255, 255, 255), Color.FromArgb(255, 234, 238, 248), ink);
            FillFlatEl(g, 174, 286, 26, 16, Blush);
            FillFlatEl(g, 338, 286, 26, 16, Blush);
            DrawEye(g, 202, 256, 24, 26, Color.FromArgb(255, 238, 108, 128));
            DrawEye(g, 310, 256, 24, 26, Color.FromArgb(255, 238, 108, 128));
            FillFlatEl(g, 256, 282, 13, 10, Color.FromArgb(255, 255, 146, 158));
            DrawSmile(g, 256, 302, 20, 8.5f, true);
            break;

        case 11: // Hamster holding sunflower seed
            FillEl(g, 156, 158, 36, 36, Color.FromArgb(255, 242, 186, 106), Color.FromArgb(255, 212, 144, 68), ink);
            FillFlatEl(g, 156, 158, 18, 18, Color.FromArgb(255, 255, 204, 198));
            FillEl(g, 356, 158, 36, 36, Color.FromArgb(255, 242, 186, 106), Color.FromArgb(255, 212, 144, 68), ink);
            FillFlatEl(g, 356, 158, 18, 18, Color.FromArgb(255, 255, 204, 198));
            FillEl(g, 256, 294, 158, 154, Color.FromArgb(255, 252, 198, 118), Color.FromArgb(255, 218, 148, 68), ink);
            FillEl(g, 256, 344, 128, 98, Color.FromArgb(255, 255, 248, 234), Color.FromArgb(255, 242, 228, 204), 0);
            FillFlatEl(g, 162, 272, 34, 24, BlushWarm);
            FillFlatEl(g, 350, 272, 34, 24, BlushWarm);
            DrawEye(g, 200, 238, 24, 26, Ink);
            DrawEye(g, 312, 238, 24, 26, Ink);
            FillFlatEl(g, 256, 262, 14, 10, Color.FromArgb(255, 244, 134, 132));
            DrawSmile(g, 256, 282, 20, 8f, true);
            // Sunflower seed held by paws!
            FillEl(g, 256, 366, 30, 42, Color.FromArgb(255, 76, 72, 74), Color.FromArgb(255, 42, 38, 42), 10f);
            using (Pen sp = new Pen(Color.FromArgb(255, 234, 230, 222), 7f)) {
                g.DrawLine(sp, 256, 332, 256, 398);
                g.DrawLine(sp, 244, 340, 242, 390);
                g.DrawLine(sp, 268, 340, 270, 390);
            }
            FillEl(g, 216, 366, 24, 18, Color.FromArgb(255, 255, 222, 202), Color.FromArgb(255, 232, 188, 162), 10f);
            FillEl(g, 296, 366, 24, 18, Color.FromArgb(255, 255, 222, 202), Color.FromArgb(255, 232, 188, 162), 10f);
            break;

        case 12: // Baby Dragon (mint emerald)
            DrawEarTri(g, new PointF(146, 326), new PointF(76, 264), new PointF(142, 246), Color.FromArgb(255, 62, 208, 162), Color.FromArgb(255, 168, 255, 226), ink);
            DrawEarTri(g, new PointF(366, 326), new PointF(436, 264), new PointF(370, 246), Color.FromArgb(255, 62, 208, 162), Color.FromArgb(255, 168, 255, 226), ink);
            FillEl(g, 256, 376, 102, 86, Color.FromArgb(255, 72, 218, 170), Color.FromArgb(255, 38, 168, 126), ink);
            FillEl(g, 256, 392, 62, 62, Color.FromArgb(255, 238, 255, 218), Color.FromArgb(255, 202, 242, 174), 0);
            // Tiny golden horns
            DrawEarTri(g, new PointF(172, 146), new PointF(166, 78), new PointF(216, 126), Color.FromArgb(255, 255, 222, 82), Color.Transparent, ink * 0.85f);
            DrawEarTri(g, new PointF(340, 146), new PointF(346, 78), new PointF(296, 126), Color.FromArgb(255, 255, 222, 82), Color.Transparent, ink * 0.85f);
            FillEl(g, 256, 236, 142, 114, Color.FromArgb(255, 84, 228, 178), Color.FromArgb(255, 42, 174, 130), ink);
            FillFlatEl(g, 168, 262, 24, 15, BlushWarm);
            FillFlatEl(g, 344, 262, 24, 15, BlushWarm);
            DrawEye(g, 198, 228, 26, 28, Color.FromArgb(255, 255, 202, 56), true);
            DrawEye(g, 314, 228, 26, 28, Color.FromArgb(255, 255, 202, 56), true);
            DrawSmile(g, 256, 268, 24, 9f, false);
            DrawGloss(g, 202, 158, 44, 18);
            break;

        case 13: // Fox (big ears, white tail tip)
            FillEl(g, 386, 356, 62, 34, Color.FromArgb(255, 246, 122, 42), Color.FromArgb(255, 204, 86, 24), ink);
            FillFlatEl(g, 422, 352, 28, 28, Color.FromArgb(255, 255, 252, 246));
            FillEl(g, 256, 376, 102, 86, Color.FromArgb(255, 246, 122, 42), Color.FromArgb(255, 204, 86, 24), ink);
            FillEl(g, 256, 394, 58, 60, Color.FromArgb(255, 255, 252, 246), Color.FromArgb(255, 238, 232, 224), 0);
            DrawEarTri(g, new PointF(118, 204), new PointF(114, 56), new PointF(236, 136), Color.FromArgb(255, 246, 122, 42), Color.FromArgb(255, 255, 246, 232), ink);
            DrawEarTri(g, new PointF(394, 204), new PointF(398, 56), new PointF(276, 136), Color.FromArgb(255, 246, 122, 42), Color.FromArgb(255, 255, 246, 232), ink);
            FillEl(g, 256, 236, 146, 114, Color.FromArgb(255, 252, 136, 48), Color.FromArgb(255, 212, 92, 26), ink);
            FillFlatEl(g, 198, 282, 54, 42, Color.FromArgb(255, 255, 252, 246));
            FillFlatEl(g, 314, 282, 54, 42, Color.FromArgb(255, 255, 252, 246));
            FillFlatEl(g, 256, 290, 62, 46, Color.FromArgb(255, 255, 252, 246));
            DrawEye(g, 196, 228, 24, 26, Color.FromArgb(255, 255, 196, 48), true);
            DrawEye(g, 316, 228, 24, 26, Color.FromArgb(255, 255, 196, 48), true);
            FillFlatEl(g, 256, 264, 17, 13, Ink);
            DrawSmile(g, 256, 288, 20, 8.5f, true);
            break;

        case 14: // Frog with leaf crown
            FillEl(g, 168, 166, 56, 56, Color.FromArgb(255, 86, 218, 108), Color.FromArgb(255, 52, 172, 74), ink);
            FillEl(g, 344, 166, 56, 56, Color.FromArgb(255, 86, 218, 108), Color.FromArgb(255, 52, 172, 74), ink);
            FillEl(g, 256, 306, 162, 136, Color.FromArgb(255, 92, 226, 112), Color.FromArgb(255, 48, 168, 72), ink);
            FillEl(g, 256, 356, 116, 78, Color.FromArgb(255, 218, 255, 196), Color.FromArgb(255, 174, 232, 152), 0);
            FillFlatEl(g, 154, 286, 30, 18, Blush);
            FillFlatEl(g, 358, 286, 30, 18, Blush);
            DrawEye(g, 172, 166, 28, 30, Ink);
            DrawEye(g, 340, 166, 28, 30, Ink);
            DrawSmile(g, 256, 284, 54, 10f, false);
            // Tiny leaf crown sprout on top!
            using (Pen stp = new Pen(Color.FromArgb(255, 42, 128, 52), 10f)) {
                g.DrawLine(stp, 256, 186, 256, 122);
            }
            FillEl(g, 226, 118, 32, 16, Color.FromArgb(255, 112, 234, 92), Color.FromArgb(255, 56, 172, 54), 9f);
            FillEl(g, 286, 118, 32, 16, Color.FromArgb(255, 112, 234, 92), Color.FromArgb(255, 56, 172, 54), 9f);
            break;

        case 15: // Giant Panda holding bamboo
            FillEl(g, 146, 126, 48, 48, Color.FromArgb(255, 54, 56, 66), Color.FromArgb(255, 28, 30, 38), ink);
            FillEl(g, 366, 126, 48, 48, Color.FromArgb(255, 54, 56, 66), Color.FromArgb(255, 28, 30, 38), ink);
            FillEl(g, 256, 376, 116, 88, Color.FromArgb(255, 255, 255, 255), Color.FromArgb(255, 228, 232, 240), ink);
            FillEl(g, 154, 376, 36, 48, Color.FromArgb(255, 54, 56, 66), Color.FromArgb(255, 28, 30, 38), ink);
            FillEl(g, 358, 376, 36, 48, Color.FromArgb(255, 54, 56, 66), Color.FromArgb(255, 28, 30, 38), ink);
            FillEl(g, 256, 232, 148, 120, Color.FromArgb(255, 255, 255, 255), Color.FromArgb(255, 232, 236, 244), ink);
            // Eye patches
            GraphicsState ps = g.Save();
            g.TranslateTransform(190, 228); g.RotateTransform(-18f);
            FillFlatEl(g, 0, 0, 42, 34, Color.FromArgb(255, 48, 50, 60));
            g.Restore(ps);
            ps = g.Save();
            g.TranslateTransform(322, 228); g.RotateTransform(18f);
            FillFlatEl(g, 0, 0, 42, 34, Color.FromArgb(255, 48, 50, 60));
            g.Restore(ps);
            DrawEye(g, 194, 226, 20, 22, Ink);
            DrawEye(g, 318, 226, 20, 22, Ink);
            FillFlatEl(g, 160, 272, 24, 15, Blush);
            FillFlatEl(g, 352, 272, 24, 15, Blush);
            FillFlatEl(g, 256, 260, 19, 14, Ink);
            DrawSmile(g, 256, 284, 22, 8.5f, true);
            // Bamboo sprig
            using (Pen bp = new Pen(Color.FromArgb(255, 76, 192, 82), 18f)) {
                bp.StartCap = LineCap.Round; bp.EndCap = LineCap.Round;
                g.DrawLine(bp, 212, 392, 318, 344);
            }
            FillEl(g, 330, 326, 26, 12, Color.FromArgb(255, 102, 224, 96), Color.FromArgb(255, 58, 164, 58), 7f);
            break;
        }
    }

    static int Main(string[] args) {
        if (args.Length < 1) { Console.WriteLine("Usage: make_pets <outDir>"); return 1; }
        string outDir = args[0];
        Directory.CreateDirectory(outDir);
        for (int i = 0; i < 16; i++) {
            using (Bitmap hi = new Bitmap(512, 512, PixelFormat.Format32bppArgb)) {
                using (Graphics g = Graphics.FromImage(hi)) {
                    g.Clear(Color.Transparent);
                    g.SmoothingMode = SmoothingMode.HighQuality;
                    g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                    g.CompositingQuality = CompositingQuality.HighQuality;
                    DrawPet(g, i);
                }
                using (Bitmap lo = new Bitmap(128, 128, PixelFormat.Format32bppArgb)) {
                    using (Graphics g = Graphics.FromImage(lo)) {
                        g.Clear(Color.Transparent);
                        g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                        g.SmoothingMode = SmoothingMode.HighQuality;
                        g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                        g.DrawImage(hi, new Rectangle(0, 0, 128, 128), new Rectangle(0, 0, 512, 512), GraphicsUnit.Pixel);
                    }
                    string f = Path.Combine(outDir, string.Format("chibi_{0:D2}.png", 25 + i));
                    lo.Save(f, ImageFormat.Png);
                }
            }
        }
        Console.WriteLine("PETS_CREATED=16");
        return 0;
    }
}
