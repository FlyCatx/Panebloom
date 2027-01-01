// PaneBloom 液态玻璃。按原有三次贝塞尔轮廓求有符号深度和内法线。
// 由 D2D 提供已模糊壁纸。最终抗锯齿遮罩仅由场景绘制一次。
#define D2D_INPUT_COUNT 1
#define D2D_INPUT0_COMPLEX
#define D2D_REQUIRES_SCENE_POSITION
#define D2D_ENTRY GlassMain
#include "d2d1effecthelpers.hlsli"

cbuffer Material : register(b0) {
    float2 sizePx;
    float radiusPx, paddingPx;
    float bandPx, displacementPx, dispersion, pixelScale;
    float fresnel, glare;
    float2 light;
    float rimAlpha, innerAlpha, glowDip, sideAlpha;
    float4 fill;
};

// 折叠到左上角。沿角心射线求同心内缩轮廓，避免宽折射带跨过最近点分界线。
float3 profile(float2 p) {
    float2 q = min(p, sizePx - p);
    float2 side = sign(sizePx * .5 - p);
    float2 n = q.x < q.y ? float2(1,0) : float2(0,1);
    float depth = min(q.x,q.y);
    [branch] if (max(q.x,q.y) < radiusPx) {
        const float h = .675, e = h * .000155;
        const float2 A = float2(0,1);
        const float2 B = float2(e,1-h);
        const float2 C = B.yx;
        const float2 D = A.yx;
        const float2 a = D-A+3*(B-C), b = 3*(C-2*B+A), c = 3*(B-A);
        float2 radial = radiusPx-q;
        float2 w = radial / max(.00001,radial.x+radial.y);
        float t = w.y;
        // 求 (1-P(t)) 与射线的叉积零点。端点的深度和法线与直边连续。
        [unroll] for (int i=0; i<3; ++i) {
            float2 ray = 1-(((a*t+b)*t+c)*t+A);
            float2 v = (3*a*t+2*b)*t+c;
            t = saturate(t-(ray.y*w.x-ray.x*w.y)/max(.1,v.x*w.y-v.y*w.x));
        }
        float2 arm = 1-(((a*t+b)*t+c)*t+A);
        float2 tangent = (3*a*t+2*b)*t+c;
        n = normalize(float2(-tangent.y,tangent.x));
        depth = radiusPx-dot(radial,arm)/dot(arm,arm);
    }
    return float3(n*side, max(0,depth));
}

D2D_PS_ENTRY(GlassMain) {
    float2 p = D2DGetScenePosition().xy - paddingPx;
    float2 q = min(p, sizePx-p);
    // 平坦区精确透传，既不染色也不改动采样坐标。
    float3 edge = float3(0,0,bandPx);
    [branch] if (min(q.x,q.y) < bandPx || max(q.x,q.y) < radiusPx)
        edge = profile(p);
    float d = edge.z;
    float u = saturate(d/max(.0001,bandPx));
    float slope = 1-smoothstep(0,1,u);
    // 倒影段在外沿变化最快，向内逐渐展开。采样深度 d+travel 只折返一次，
    // 带尾以单位斜率接回背景。带宽与位移分开，零强度严格原位采样。
    // 两侧也沿内法线逐渐增大折射率变化。以法线的平方混合曲线，
    // 角部连续过渡，不按最近边切换。内端采样位移和一阶导数同时归零。
    float lateral = saturate(edge.x*edge.x);
    float curve = u + .28*lateral*u*(1-u);
    float tail = 1-curve;
    float travel = displacementPx * tail*tail * (1-.55*curve);
    // 在同一内缩轮廓上同时收拢两个坐标。相邻直边提前转入圆角，角平分线
    // 不切换方向、不衰减跨度。切向 smoothstep 最大导数为 1.5，限制其跨度
    // 使采样点保持原顺序，中心线前切向位移和导数均归零。
    float2 span = max(.001, min(sizePx*.5-d, radiusPx+1.9*travel));
    float2 along = saturate((q-d)/span);
    float2 offset = sign(sizePx*.5-p) * travel * (1-smoothstep(0,1,along));
    float4 color = D2DSampleInputAtOffset(0, offset);
    [branch] if (slope > 0 && dispersion > 0 && displacementPx > 0) {
        float2 split = offset * (dispersion*slope);
        color.r = D2DSampleInputAtOffset(0, (offset+split)).r;
        color.b = D2DSampleInputAtOffset(0, (offset-split)).b;
    }
    // 菜单底色覆盖到轮廓，再与小组件共用边光，避免留出一圈未着色的壁纸。
    color.rgb = lerp(color.rgb, fill.rgb * color.a, fill.a);
    // 沿圆角法线分区，白边及内光在转向侧面之前消退，暗边单独起笔。
    float alignment = dot(edge.xy,light);
    float horizontal = smoothstep(.52,.95,edge.y*edge.y);
    float vertical = smoothstep(.52,.95,lateral);
    float depthDip = d/pixelScale;
    float rim = 1-smoothstep(.05,1.28,depthDip);
    float inner = 1-smoothstep(0,glowDip,depthDip);
    float luma = saturate(dot(color.rgb,float3(.2126,.7152,.0722))/max(color.a,.001));
    float energy = fresnel*.62 + glare*(.26+.34*alignment*alignment);
    float adaptive = .70+.30*smoothstep(.025,.40,luma);
    float shine = (rim*rimAlpha + inner*inner*innerAlpha) * horizontal * adaptive * energy;
    // 深灰压边仅向内变暗，暗色壁纸上也不产生亮线。
    float sideRim = 1-smoothstep(.18,1.48,depthDip);
    float grey = sideRim * sideAlpha * vertical * saturate(1.5*fresnel+.25*glare);
    float3 charcoal = min(color.rgb*.32, color.aaa*.11);
    color.rgb = lerp(color.rgb,charcoal,saturate(grey));
    color.rgb = lerp(color.rgb,color.aaa,saturate(shine));
    return color;
}
