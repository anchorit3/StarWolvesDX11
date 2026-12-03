// Star Wolves DX11 Renderer - HDR Mip-Chain Bloom & Tone Mapping Post-Process

Texture2D SrcTex   : register(t0);
Texture2D BloomTex : register(t1);
SamplerState LinearClamp : register(s0);

cbuffer CBPost : register(b0)
{
    float2 TexelSize;
    float  BloomThreshold;
    float  BloomKnee;

    float  BloomIntensity;
    float  Exposure;
    uint   ToneMapMode; // 0 = ACES Filmic, 1 = Reinhard, 2 = Neutral
    float  FilterRadius;
};

struct PSInput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};

PSInput VSFullscreen(uint vid : SV_VertexID)
{
    PSInput output;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    output.Pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    output.UV  = uv;
    return output;
}

float3 ToLinear(float3 c)
{
    float3 s = min(max(c, 0.0f), 1.0f);
    return pow(s, 2.2f) + max(c - 1.0f, 0.0f);
}

float3 ToSRGB(float3 c)
{
    return pow(max(c, 0.0f), 1.0f / 2.2f);
}

float Luminance(float3 c)
{
    return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float3 SoftThreshold(float3 color, float threshold, float knee)
{
    float br = max(color.r, max(color.g, color.b));
    float soft = br - threshold + knee;
    soft = clamp(soft, 0.0f, 2.0f * knee);
    soft = (soft * soft) / (4.0f * max(knee, 1e-5f));
    float contrib = max(soft, br - threshold);
    contrib /= max(br, 1e-5f);
    return color * max(contrib, 0.0f);
}

float3 ToneMapACES(float3 x)
{
    x *= 1.25f;
    return saturate((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f));
}

float3 ToneMapReinhard(float3 x)
{
    const float Lwhite = 3.0f;
    float L = Luminance(x);
    if (L <= 1e-5f)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }
    float newL = (L * (1.0f + L / (Lwhite * Lwhite))) / (1.0f + L);
    return saturate(x * (newL / L));
}

float4 PSPrefilter(PSInput input) : SV_TARGET
{
    float2 o = TexelSize;
    float3 c0 = ToLinear(max(SrcTex.Sample(LinearClamp, input.UV + float2(-o.x, -o.y)).rgb, 0.0f));
    float3 c1 = ToLinear(max(SrcTex.Sample(LinearClamp, input.UV + float2( o.x, -o.y)).rgb, 0.0f));
    float3 c2 = ToLinear(max(SrcTex.Sample(LinearClamp, input.UV + float2(-o.x,  o.y)).rgb, 0.0f));
    float3 c3 = ToLinear(max(SrcTex.Sample(LinearClamp, input.UV + float2( o.x,  o.y)).rgb, 0.0f));

    // Karis average to suppress single-pixel flicker on 4K lasers and starfields
    float w0 = 1.0f / (1.0f + Luminance(c0));
    float w1 = 1.0f / (1.0f + Luminance(c1));
    float w2 = 1.0f / (1.0f + Luminance(c2));
    float w3 = 1.0f / (1.0f + Luminance(c3));

    float3 avg = (c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3) / max(w0 + w1 + w2 + w3, 1e-5f);
    float3 res = SoftThreshold(avg, BloomThreshold, BloomKnee);
    return float4(max(res, 0.0f), 1.0f);
}

float4 PSDownsample(PSInput input) : SV_TARGET
{
    float x = TexelSize.x;
    float y = TexelSize.y;
    float2 uv = input.UV;

    float3 a = SrcTex.Sample(LinearClamp, float2(uv.x - 2.0f * x, uv.y + 2.0f * y)).rgb;
    float3 b = SrcTex.Sample(LinearClamp, float2(uv.x,            uv.y + 2.0f * y)).rgb;
    float3 c = SrcTex.Sample(LinearClamp, float2(uv.x + 2.0f * x, uv.y + 2.0f * y)).rgb;

    float3 d = SrcTex.Sample(LinearClamp, float2(uv.x - 2.0f * x, uv.y)).rgb;
    float3 e = SrcTex.Sample(LinearClamp, float2(uv.x,            uv.y)).rgb;
    float3 f = SrcTex.Sample(LinearClamp, float2(uv.x + 2.0f * x, uv.y)).rgb;

    float3 g = SrcTex.Sample(LinearClamp, float2(uv.x - 2.0f * x, uv.y - 2.0f * y)).rgb;
    float3 h = SrcTex.Sample(LinearClamp, float2(uv.x,            uv.y - 2.0f * y)).rgb;
    float3 i = SrcTex.Sample(LinearClamp, float2(uv.x + 2.0f * x, uv.y - 2.0f * y)).rgb;

    float3 j = SrcTex.Sample(LinearClamp, float2(uv.x - x, uv.y + y)).rgb;
    float3 k = SrcTex.Sample(LinearClamp, float2(uv.x + x, uv.y + y)).rgb;
    float3 l = SrcTex.Sample(LinearClamp, float2(uv.x - x, uv.y - y)).rgb;
    float3 m = SrcTex.Sample(LinearClamp, float2(uv.x + x, uv.y - y)).rgb;

    float3 ds = e * 0.125f;
    ds += (a + c + g + i) * 0.03125f;
    ds += (b + d + f + h) * 0.0625f;
    ds += (j + k + l + m) * 0.125f;
    return float4(max(ds, 0.0f), 1.0f);
}

float4 PSUpsample(PSInput input) : SV_TARGET
{
    float x = TexelSize.x * FilterRadius;
    float y = TexelSize.y * FilterRadius;
    float2 uv = input.UV;

    float3 a = SrcTex.Sample(LinearClamp, float2(uv.x - x, uv.y + y)).rgb;
    float3 b = SrcTex.Sample(LinearClamp, float2(uv.x,     uv.y + y)).rgb;
    float3 c = SrcTex.Sample(LinearClamp, float2(uv.x + x, uv.y + y)).rgb;

    float3 d = SrcTex.Sample(LinearClamp, float2(uv.x - x, uv.y)).rgb;
    float3 e = SrcTex.Sample(LinearClamp, float2(uv.x,     uv.y)).rgb;
    float3 f = SrcTex.Sample(LinearClamp, float2(uv.x + x, uv.y)).rgb;

    float3 g = SrcTex.Sample(LinearClamp, float2(uv.x - x, uv.y - y)).rgb;
    float3 h = SrcTex.Sample(LinearClamp, float2(uv.x,     uv.y - y)).rgb;
    float3 i = SrcTex.Sample(LinearClamp, float2(uv.x + x, uv.y - y)).rgb;

    float3 upsample = e * 4.0f;
    upsample += (b + d + f + h) * 2.0f;
    upsample += (a + c + g + i);
    upsample *= (1.0f / 16.0f);
    return float4(max(upsample, 0.0f), 1.0f);
}

float4 PSComposite(PSInput input) : SV_TARGET
{
    float3 scene = ToLinear(max(SrcTex.Sample(LinearClamp, input.UV).rgb, 0.0f));
    float3 bloom = max(BloomTex.Sample(LinearClamp, input.UV).rgb, 0.0f);

    float3 hdr = (scene + bloom * BloomIntensity) * Exposure;
    float3 mapped;
    if (ToneMapMode == 0u)
    {
        mapped = ToneMapACES(hdr);
    }
    else if (ToneMapMode == 1u)
    {
        mapped = ToneMapReinhard(hdr);
    }
    else
    {
        mapped = saturate(hdr);
    }

    return float4(ToSRGB(mapped), 1.0f);
}

float4 PSPassthrough(PSInput input) : SV_TARGET
{
    return float4(SrcTex.Sample(LinearClamp, input.UV).rgb, 1.0f);
}
