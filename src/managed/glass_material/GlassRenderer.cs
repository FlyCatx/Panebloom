// 功能：在 C# NativeAOT 中以静态或动态壁纸像素绘制玻璃。
// 主要函数：Render 接收有界 C ABI 帧，计算圆角透镜、色散、柔化、着色与边缘高光。
// 所有权：调用者持有输入/输出缓冲区；高斯中间缓冲在调用期间从池中借用。
// 算法独立实现；参考 DeskCanvas 的视觉目标，没有复制其 CC BY-NC-SA 源码。

using System;
using System.Buffers;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace DesktopWidget.GlassMaterial;

[StructLayout(LayoutKind.Sequential)]
public struct GlassFrame
{
    public int Width, Height, SourceWidth, SourceHeight, SourcePitch;
    public float CardX, CardY, DrawX, DrawY, DrawWidth, DrawHeight;
    public float StepX, StepY;
    public float Radius, Refraction, Dispersion, Blur, Tint, Highlight, LightAngle;
    public uint BackgroundBgra;
    public int Tile, LightMode;
}

public static unsafe class GlassRenderer
{
    private static void Filter(byte* source, byte* output, int width, int height,
        float sigma, bool horizontal)
    {
        if (sigma < 0.25f)
        {
            long size = (long)width * height * 4;
            Buffer.MemoryCopy(source, output, size, size);
            return;
        }

        int radius = KernelRadius(sigma);
        Span<float> weights = stackalloc float[radius + 1];
        float sum = 1;
        weights[0] = 1;
        for (int i = 1; i <= radius; i++)
        {
            float distance = i / sigma;
            weights[i] = MathF.Exp(-0.5f * distance * distance);
            sum += 2 * weights[i];
        }
        for (int i = 0; i <= radius; i++) weights[i] /= sum;

        for (int y = 0; y < height; y++)
        {
            int origin = y * width;
            for (int x = 0; x < width; x++)
            {
                int pixel = (origin + x) * 4;
                float b = source[pixel] * weights[0];
                float g = source[pixel + 1] * weights[0];
                float r = source[pixel + 2] * weights[0];
                int axis = horizontal ? x : y;
                int maximum = horizontal ? width - 1 : height - 1;
                int stride = horizontal ? 4 : width * 4;
                for (int i = 1; i <= radius; i++)
                {
                    int before = pixel - Math.Min(i, axis) * stride;
                    int after = pixel + Math.Min(i, maximum - axis) * stride;
                    float weight = weights[i];
                    b += (source[before] + source[after]) * weight;
                    g += (source[before + 1] + source[after + 1]) * weight;
                    r += (source[before + 2] + source[after + 2]) * weight;
                }
                output[pixel] = Clamp(b);
                output[pixel + 1] = Clamp(g);
                output[pixel + 2] = Clamp(r);
                output[pixel + 3] = 255;
            }
        }
    }

    [UnmanagedCallersOnly(EntryPoint = "dw_glass_render_v4", CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int Render(byte* source, ulong sourceCapacity, byte* output,
        ulong outputCapacity, GlassFrame* frame)
    {
        if (source is null || output is null || frame is null) return 1;
        GlassFrame f = *frame;
        if (f.Width < 1 || f.Height < 1 || f.Width > 2048 || f.Height > 2048 ||
            f.SourceWidth < 1 || f.SourceHeight < 1 ||
            f.SourceWidth > 8192 || f.SourceHeight > 8192 || f.SourcePitch < f.SourceWidth * 4 ||
            sourceCapacity < (ulong)f.SourcePitch * (uint)f.SourceHeight ||
            outputCapacity < (ulong)f.Width * (uint)f.Height * 4 ||
            !(f.DrawWidth > 0) || !(f.DrawHeight > 0) ||
            !(f.StepX >= 1 && f.StepX <= 4 && f.StepY >= 1 && f.StepY <= 4) ||
            !float.IsFinite(f.CardX) || !float.IsFinite(f.CardY) ||
            !float.IsFinite(f.DrawX) || !float.IsFinite(f.DrawY) ||
            !float.IsFinite(f.DrawWidth) || !float.IsFinite(f.DrawHeight) ||
            !float.IsFinite(f.Radius) || !float.IsFinite(f.Refraction) ||
            !float.IsFinite(f.Dispersion) || !float.IsFinite(f.Blur) ||
            !float.IsFinite(f.Tint) || !float.IsFinite(f.Highlight) ||
            !float.IsFinite(f.LightAngle)) return 2;

        f.Radius = Math.Clamp(f.Radius, 0, Math.Min(f.Width, f.Height) * 0.5f);
        f.Refraction = Math.Clamp(f.Refraction, 0, 160);
        f.Dispersion = Math.Clamp(f.Dispersion, 0, 32);
        f.Blur = Math.Clamp(f.Blur, 0, 192);
        f.Tint = Math.Clamp(f.Tint, 0, 0.9f);
        f.Highlight = Math.Clamp(f.Highlight, 0, 1);
        if (f.Blur < 0.25f && f.StepX == 1 && f.StepY == 1)
        {
            Refract(source, output, f, f.Width, f.Height, 0, 0);
            Finish(output, output, f, f.Width, f.Height, 0, 0);
            return 0;
        }

        int padX = KernelRadius(f.Blur / f.StepX) + 1;
        int padY = KernelRadius(f.Blur / f.StepY) + 1;
        int width = (int)MathF.Ceiling(f.Width / f.StepX) + 2 * padX;
        int height = (int)MathF.Ceiling(f.Height / f.StepY) + 2 * padY;
        int length = width * height * 4;
        byte[] refracted = ArrayPool<byte>.Shared.Rent(length);
        byte[] intermediate = ArrayPool<byte>.Shared.Rent(length);
        try
        {
            fixed (byte* a = refracted, b = intermediate)
            {
                Refract(source, a, f, width, height, padX, padY);
                Filter(a, b, width, height, f.Blur / f.StepX, true);
                Filter(b, a, width, height, f.Blur / f.StepY, false);
                Finish(a, output, f, width, height, padX, padY);
            }
        }
        finally
        {
            ArrayPool<byte>.Shared.Return(intermediate);
            ArrayPool<byte>.Shared.Return(refracted);
        }
        return 0;
    }

    private static int KernelRadius(float sigma) => (int)MathF.Min(96, MathF.Ceiling(3 * sigma));

    // 折射只从壁纸取样。延伸到组件外的像素也参加高斯卷积。
    private static void Refract(byte* source, byte* dest, GlassFrame f, int width, int height,
        int padX, int padY)
    {
        float halfW = f.Width * 0.5f, halfH = f.Height * 0.5f;
        float rim = Math.Max(0.5f, f.Radius * 0.60f);
        bool displaced = f.Refraction > 0 || f.Dispersion > 0;
        for (int y = 0; y < height; ++y)
        {
            float py = (y - padY + 0.5f) * f.StepY;
            for (int x = 0; x < width; ++x)
            {
                float px = (x - padX + 0.5f) * f.StepX;
                float sx = f.CardX + px, sy = f.CardY + py;
                float chroma = 0, nx = 0, ny = 0;
                if (displaced)
                {
                    float distance = Edge(px - halfW, py - halfH, halfW, halfH, f.Radius,
                        out nx, out ny);
                    float depth = Math.Clamp(1 - MathF.Abs(distance) / rim, 0, 1);
                    float curve = depth * depth;
                    sx -= nx * f.Refraction * curve;
                    sy -= ny * f.Refraction * curve;
                    chroma = f.Dispersion * curve * Math.Clamp((px - halfW) * (py - halfH) /
                        MathF.Max(halfW * halfH, 1), -1, 1);
                }
                SampleOne(source, f, sx, sy, out float r, out float g, out float b);
                if (MathF.Abs(chroma) >= 0.1f)
                {
                    SampleOne(source, f, sx + nx * chroma, sy + ny * chroma, out r, out _, out _);
                    SampleOne(source, f, sx - nx * chroma, sy - ny * chroma, out _, out _, out b);
                }
                int i = (y * width + x) * 4;
                dest[i] = Clamp(b);
                dest[i + 1] = Clamp(g);
                dest[i + 2] = Clamp(r);
                dest[i + 3] = 255;
            }
        }
    }

    // 光学背景可以降采样。染色和炫光按最终物理像素计算，透明覆盖率由宿主合成。
    private static void Finish(byte* source, byte* output, GlassFrame f, int width, int height,
        int padX, int padY)
    {
        if (source == output && f.Tint == 0 && f.Highlight == 0) return;
        float halfW = f.Width * 0.5f, halfH = f.Height * 0.5f;
        float radians = f.LightAngle * (MathF.PI / 180f);
        float lightX = MathF.Cos(radians), lightY = MathF.Sin(radians);
        float strength = (f.LightMode != 0 ? 46f : 83f) * f.Highlight;
        float keep = 1 - f.Tint;
        float coatB = (f.LightMode != 0 ? 250 : 57) * f.Tint;
        float coatG = (f.LightMode != 0 ? 236 : 39) * f.Tint;
        float coatR = (f.LightMode != 0 ? 226 : 22) * f.Tint;
        for (int y = 0; y < f.Height; ++y)
        {
            float v = (y + 0.5f) / f.StepY + padY - 0.5f;
            int iy = (int)MathF.Floor(v);
            int nextY = Math.Min(iy + 1, height - 1);
            for (int x = 0; x < f.Width; ++x)
            {
                float u = (x + 0.5f) / f.StepX + padX - 0.5f;
                int ix = (int)MathF.Floor(u);
                int nextX = Math.Min(ix + 1, width - 1);
                byte* ul = source + (iy * width + ix) * 4;
                byte* ur = source + (iy * width + nextX) * 4;
                byte* ll = source + (nextY * width + ix) * 4;
                byte* lr = source + (nextY * width + nextX) * 4;
                float glow = 0;
                if (strength > 0 && (MathF.Abs(x + 0.5f - halfW) >= halfW - f.Radius - 3 ||
                                     MathF.Abs(y + 0.5f - halfH) >= halfH - f.Radius - 3))
                {
                    float distance = Edge(x + 0.5f - halfW, y + 0.5f - halfH,
                        halfW, halfH, f.Radius, out float nx, out float ny);
                    float edge = Math.Clamp(1 - MathF.Abs(distance) / 2.2f, 0, 1);
                    glow = strength * edge * (0.25f + 0.75f * MathF.Max(0, -nx * lightX - ny * lightY));
                }
                int i = (y * f.Width + x) * 4;
                float dx = u - ix, dy = v - iy;
                output[i] = Clamp(Bilinear(ul[0], ur[0], ll[0], lr[0], dx, dy) * keep + coatB + glow);
                output[i + 1] = Clamp(Bilinear(ul[1], ur[1], ll[1], lr[1], dx, dy) * keep + coatG + glow);
                output[i + 2] = Clamp(Bilinear(ul[2], ur[2], ll[2], lr[2], dx, dy) * keep + coatR + glow);
                output[i + 3] = 255;
            }
        }
    }

    // 与 CreateBezierRoundedRect 使用相同的控制点。角部沿径向找到曲线，再以切线估算距离。
    private static float Edge(float x, float y, float halfW, float halfH, float radius,
        out float nx, out float ny)
    {
        float qx = MathF.Abs(x) - halfW + radius;
        float qy = MathF.Abs(y) - halfH + radius;
        if (qx <= 0 || qy <= 0 || radius == 0)
        {
            nx = qx >= qy ? MathF.CopySign(1, x) : 0;
            ny = qy > qx ? MathF.CopySign(1, y) : 0;
            return MathF.Max(qx, qy) - radius;
        }

        const float handle = 0.675f;
        const float epsilon = handle * 0.000155f;
        float lo = 0, hi = 1;
        for (int i = 0; i < 10; ++i)
        {
            float t = (lo + hi) * 0.5f;
            Corner(t, out float cx, out float cy);
            if (cx * qy > cy * qx) lo = t;
            else hi = t;
        }
        float u = (lo + hi) * 0.5f, v = 1 - u;
        Corner(u, out float edgeX, out float edgeY);
        float tx = v * v * (-epsilon) + 2 * v * u * (handle - 1 + epsilon) - u * u * handle;
        float ty = v * v * handle + 2 * v * u * (1 - epsilon - handle) + u * u * epsilon;
        float length = MathF.Sqrt(tx * tx + ty * ty);
        float normalX = ty / length, normalY = -tx / length;
        nx = MathF.CopySign(normalX, x);
        ny = MathF.CopySign(normalY, y);
        return (qx - radius * edgeX) * normalX + (qy - radius * edgeY) * normalY;

        static void Corner(float t, out float cx, out float cy)
        {
            float s = 1 - t;
            cx = s * s * s + 3 * s * s * t * (1 - epsilon) + 3 * s * t * t * handle;
            cy = t * t * t + 3 * t * t * s * (1 - epsilon) + 3 * t * s * s * handle;
        }
    }

    private static byte Clamp(float value) => (byte)Math.Clamp(MathF.Round(value), 0, 255);

    private static void SampleOne(byte* source, GlassFrame f, float x, float y,
        out float r, out float g, out float b)
    {
        float u = (x - f.DrawX) * f.SourceWidth / f.DrawWidth;
        float v = (y - f.DrawY) * f.SourceHeight / f.DrawHeight;
        if (f.Tile < 0)
        {
            // 实时帧已经覆盖整屏，靠屏幕边缘时沿用最外侧像素。
            u = Math.Clamp(u, 0.5f, f.SourceWidth - 0.5f);
            v = Math.Clamp(v, 0.5f, f.SourceHeight - 0.5f);
        }
        else if (f.Tile > 0)
        {
            u = ((u % f.SourceWidth) + f.SourceWidth) % f.SourceWidth;
            v = ((v % f.SourceHeight) + f.SourceHeight) % f.SourceHeight;
        }
        if (u < 0 || v < 0 || u >= f.SourceWidth || v >= f.SourceHeight)
        {
            b = f.BackgroundBgra & 255;
            g = (f.BackgroundBgra >> 8) & 255;
            r = (f.BackgroundBgra >> 16) & 255;
            return;
        }
        u -= 0.5f;
        v -= 0.5f;
        int ix = (int)MathF.Floor(u), iy = (int)MathF.Floor(v);
        float dx = u - ix, dy = v - iy;
        bool tile = f.Tile > 0;
        int x0 = tile ? (ix + f.SourceWidth) % f.SourceWidth : Math.Clamp(ix, 0, f.SourceWidth - 1);
        int x1 = tile ? (ix + 1) % f.SourceWidth : Math.Clamp(ix + 1, 0, f.SourceWidth - 1);
        int y0 = tile ? (iy + f.SourceHeight) % f.SourceHeight : Math.Clamp(iy, 0, f.SourceHeight - 1);
        int y1 = tile ? (iy + 1) % f.SourceHeight : Math.Clamp(iy + 1, 0, f.SourceHeight - 1);
        byte* ul = source + y0 * f.SourcePitch + x0 * 4;
        byte* ur = source + y0 * f.SourcePitch + x1 * 4;
        byte* ll = source + y1 * f.SourcePitch + x0 * 4;
        byte* lr = source + y1 * f.SourcePitch + x1 * 4;
        b = Bilinear(ul[0], ur[0], ll[0], lr[0], dx, dy);
        g = Bilinear(ul[1], ur[1], ll[1], lr[1], dx, dy);
        r = Bilinear(ul[2], ur[2], ll[2], lr[2], dx, dy);
    }

    private static float Bilinear(float ul, float ur, float ll, float lr, float x, float y)
    {
        float top = ul + (ur - ul) * x;
        float bottom = ll + (lr - ll) * x;
        return top + (bottom - top) * y;
    }
}
