// Star Wolves DX11 Renderer - Direct3D 9 Fixed-Function Pipeline Uber-Shader
// Row-major matrices matching D3DMATRIX row-vector multiplication: mul(v, M)

Texture2D Tex0 : register(t0);
Texture2D Tex1 : register(t1);
SamplerState Samp0 : register(s0);
SamplerState Samp1 : register(s1);

struct LightData
{
    uint   Type;      // 1 = Point, 2 = Spot, 3 = Directional
    float  Range;
    float  Falloff;
    float  Atten0;

    float4 Diffuse;
    float4 Specular;
    float4 Ambient;
    float4 Position;
    float4 Direction;

    float  Atten1;
    float  Atten2;
    float  Theta;
    float  Phi;
};

cbuffer CBTransform : register(b0)
{
    row_major float4x4 World;
    row_major float4x4 View;
    row_major float4x4 Proj;
    row_major float4x4 WorldViewProj;
    row_major float4x4 WorldInvTranspose;
    row_major float4x4 TexMatrix0;
    row_major float4x4 TexMatrix1;

    float4 Viewport;          // x=width, y=height, z=1/width, w=1/height
    float4 ViewportOrigin;    // x=vpX, y=vpY, z=minZ, w=maxZ

    uint   IsXYZRHW;
    uint   HasNormal;
    uint   HasDiffuse;
    uint   HasSpecular;

    uint   NumTexCoords;
    uint   LightingEnable;
    uint   ColorVertex;
    uint   NormalizeNormals;

    uint   TexCoordIndex0;
    uint   TexCoordIndex1;
    uint   TexTransformFlags0;
    uint   TexTransformFlags1;

    uint   SpecularEnable;
    uint   FogEnableVS;
    uint   FogModeVS;
    uint   PadVS;
};

cbuffer CBLighting : register(b1)
{
    float4 GlobalAmbient;
    float4 MatDiffuse;
    float4 MatAmbient;
    float4 MatSpecular;
    float4 MatEmissive; // .a = Power
    float4 CameraPosWorld;
    uint   ActiveLightMask;
    float3 PadLight;
    LightData Lights[8];
};

cbuffer CBPixel : register(b2)
{
    uint4  TSSColorOp;     // x=stage0, y=stage1
    uint4  TSSColorArg1;   // x=stage0, y=stage1
    uint4  TSSColorArg2;   // x=stage0, y=stage1
    uint4  TSSAlphaOp;     // x=stage0, y=stage1
    uint4  TSSAlphaArg1;   // x=stage0, y=stage1
    uint4  TSSAlphaArg2;   // x=stage0, y=stage1

    uint   HasTexture0;
    uint   HasTexture1;
    uint   AlphaTestEnable;
    uint   AlphaFunc;

    float4 TextureFactor;
    float4 FogColor;

    float  AlphaRef;       // [0..1]
    uint   FogEnablePS;
    uint   FogModePS;
    uint   SpecularEnablePS;

    float  FogStart;
    float  FogEnd;
    float  FogDensity;
    uint   OverrideFlags;  // bit0=disableFog, bit1=disableAlphaTest

    float  HdrOutputGain;
    float3 PadPS;
};

struct VSInput
{
    float4 Pos      : POSITION;
    float3 Normal   : NORMAL;
    float4 Diffuse  : COLOR0;
    float4 Specular : COLOR1;
    float2 Tex0     : TEXCOORD0;
    float2 Tex1     : TEXCOORD1;
};

struct PSInput
{
    float4 Pos      : SV_POSITION;
    float4 Diffuse  : COLOR0;
    float4 Specular : COLOR1;
    float4 Tex0     : TEXCOORD0;
    float4 Tex1     : TEXCOORD1;
    float  FogDepth : TEXCOORD2;
};

float4 ComputeTexCoord(uint tci, uint ttff, row_major float4x4 texMat,
                       float2 uv0, float2 uv1, float3 posView, float3 normView)
{
    uint srcMode = tci & 0xFFFF0000u;
    uint idx     = tci & 0x0000FFFFu;

    float4 tc = float4(0.0f, 0.0f, 0.0f, 1.0f);
    if (srcMode == 0x00010000u) // D3DTSS_TCI_CAMERASPACENORMAL
    {
        tc = float4(normView, 1.0f);
    }
    else if (srcMode == 0x00020000u) // D3DTSS_TCI_CAMERASPACEPOSITION
    {
        tc = float4(posView, 1.0f);
    }
    else if (srcMode == 0x00030000u) // D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR
    {
        float3 v = normalize(posView);
        float3 n = normalize(normView);
        tc = float4(reflect(v, n), 1.0f);
    }
    else if (srcMode == 0x00040000u) // D3DTSS_TCI_SPHEREMAP
    {
        float3 v = normalize(posView);
        float3 n = normalize(normView);
        float3 r = reflect(v, n);
        float m = 2.0f * sqrt(r.x * r.x + r.y * r.y + (r.z + 1.0f) * (r.z + 1.0f));
        tc = float4(r.x / max(m, 1e-5f) + 0.5f, -r.y / max(m, 1e-5f) + 0.5f, 0.0f, 1.0f);
    }
    else
    {
        float2 chosen = (idx == 1u && NumTexCoords >= 2u) ? uv1 : uv0;
        tc = float4(chosen, 0.0f, 1.0f);
    }

    uint count = ttff & 0xFFu;
    if (count != 0u)
    {
        tc = mul(tc, texMat);
        // D3DTTFF_PROJECTED = 0x100
        if ((ttff & 0x100u) != 0u && count >= 2u)
        {
            float denom = (count == 2u) ? tc.y : ((count == 3u) ? tc.z : tc.w);
            if (abs(denom) > 1e-6f)
            {
                tc.xy /= denom;
            }
        }
    }
    return tc;
}

PSInput VSMain(VSInput input)
{
    PSInput output;

    float4 baseDiffuse  = (HasDiffuse != 0u)  ? input.Diffuse  : float4(1.0f, 1.0f, 1.0f, 1.0f);
    float4 baseSpecular = (HasSpecular != 0u) ? input.Specular : float4(0.0f, 0.0f, 0.0f, 0.0f);

    if (IsXYZRHW != 0u)
    {
        float x = input.Pos.x - ViewportOrigin.x;
        float y = input.Pos.y - ViewportOrigin.y;
        float ndcX = ((x + 0.5f) * Viewport.z) * 2.0f - 1.0f;
        float ndcY = 1.0f - ((y + 0.5f) * Viewport.w) * 2.0f;
        float ndcZ = saturate(input.Pos.z);
        float w    = (input.Pos.w > 1e-6f) ? (1.0f / input.Pos.w) : 1.0f;

        output.Pos      = float4(ndcX * w, ndcY * w, ndcZ * w, w);
        output.Diffuse  = baseDiffuse;
        output.Specular = baseSpecular;
        output.Tex0     = float4(input.Tex0, 0.0f, 1.0f);
        output.Tex1     = float4((NumTexCoords >= 2u) ? input.Tex1 : input.Tex0, 0.0f, 1.0f);
        output.FogDepth = 0.0f;
        return output;
    }

    float4 posWorld4 = mul(float4(input.Pos.xyz, 1.0f), World);
    float4 posView4  = mul(posWorld4, View);
    output.Pos       = mul(float4(input.Pos.xyz, 1.0f), WorldViewProj);
    output.FogDepth  = abs(posView4.z);

    float3 normWorld = float3(0.0f, 0.0f, 1.0f);
    if (HasNormal != 0u)
    {
        normWorld = mul(input.Normal, (float3x3)WorldInvTranspose);
        float nLen = length(normWorld);
        if (nLen > 1e-6f && NormalizeNormals != 0u)
        {
            normWorld /= nLen;
        }
    }
    float3 normView = mul(normWorld, (float3x3)View);

    if (LightingEnable != 0u)
    {
        float4 matDiff = (ColorVertex != 0u && HasDiffuse != 0u) ? baseDiffuse : MatDiffuse;
        float4 matAmb  = MatAmbient;
        float4 matSpec = (ColorVertex != 0u && HasSpecular != 0u) ? baseSpecular : MatSpecular;

        float3 diffAccum = GlobalAmbient.rgb * matAmb.rgb + MatEmissive.rgb;
        float3 specAccum = float3(0.0f, 0.0f, 0.0f);
        float3 n = (length(normWorld) > 1e-6f) ? normalize(normWorld) : float3(0.0f, 0.0f, 1.0f);
        float3 viewDir = normalize(CameraPosWorld.xyz - posWorld4.xyz);

        [unroll]
        for (uint i = 0u; i < 8u; ++i)
        {
            if ((ActiveLightMask & (1u << i)) == 0u)
                continue;

            LightData L = Lights[i];
            float3 lightDir = float3(0.0f, 0.0f, 1.0f);
            float  atten    = 1.0f;

            if (L.Type == 3u) // Directional
            {
                float dLen = length(L.Direction.xyz);
                lightDir = (dLen > 1e-6f) ? (-L.Direction.xyz / dLen) : float3(0.0f, 1.0f, 0.0f);
            }
            else // Point or Spot
            {
                float3 toLight = L.Position.xyz - posWorld4.xyz;
                float dist = length(toLight);
                if (dist > L.Range)
                    continue;
                lightDir = (dist > 1e-6f) ? (toLight / dist) : float3(0.0f, 1.0f, 0.0f);
                float denom = L.Atten0 + L.Atten1 * dist + L.Atten2 * dist * dist;
                atten = (denom > 1e-6f) ? saturate(1.0f / denom) : 1.0f;

                if (L.Type == 2u) // Spot
                {
                    float3 spotDir = normalize(L.Direction.xyz);
                    float rho = dot(-lightDir, spotDir);
                    float cosPhi   = cos(L.Phi * 0.5f);
                    float cosTheta = cos(L.Theta * 0.5f);
                    if (rho <= cosPhi)
                    {
                        atten = 0.0f;
                    }
                    else if (rho < cosTheta)
                    {
                        float t = (rho - cosPhi) / max(cosTheta - cosPhi, 1e-5f);
                        atten *= pow(saturate(t), max(L.Falloff, 0.001f));
                    }
                }
            }

            float ndotl = saturate(dot(n, lightDir));
            diffAccum += atten * (L.Ambient.rgb * matAmb.rgb + ndotl * L.Diffuse.rgb * matDiff.rgb);

            if (SpecularEnable != 0u && ndotl > 0.0f && MatEmissive.a > 0.0f)
            {
                float3 h = normalize(lightDir + viewDir);
                float specPow = pow(saturate(dot(n, h)), MatEmissive.a);
                specAccum += atten * specPow * L.Specular.rgb * matSpec.rgb;
            }
        }

        output.Diffuse  = float4(saturate(diffAccum), saturate(matDiff.a));
        output.Specular = float4(saturate(specAccum), 1.0f);
    }
    else
    {
        output.Diffuse  = baseDiffuse;
        output.Specular = baseSpecular;
    }

    output.Tex0 = ComputeTexCoord(TexCoordIndex0, TexTransformFlags0, TexMatrix0,
                                  input.Tex0, input.Tex1, posView4.xyz, normView);
    output.Tex1 = ComputeTexCoord(TexCoordIndex1, TexTransformFlags1, TexMatrix1,
                                  input.Tex0, input.Tex1, posView4.xyz, normView);
    return output;
}

float4 ResolveArg(uint arg, float4 currentCol, float4 diffuseCol, float4 specularCol, float4 texCol, float4 tempCol)
{
    uint sel = arg & 0x0Fu;
    float4 val = currentCol;
    if (sel == 0u)      val = diffuseCol;     // D3DTA_DIFFUSE
    else if (sel == 1u) val = currentCol;     // D3DTA_CURRENT
    else if (sel == 2u) val = texCol;         // D3DTA_TEXTURE
    else if (sel == 3u) val = TextureFactor;  // D3DTA_TFACTOR
    else if (sel == 4u) val = specularCol;    // D3DTA_SPECULAR
    else if (sel == 5u) val = tempCol;        // D3DTA_TEMP

    if ((arg & 0x10u) != 0u) // D3DTA_COMPLEMENT
        val = 1.0f - val;
    if ((arg & 0x20u) != 0u) // D3DTA_ALPHAREPLICATE
        val.rgb = val.aaa;

    return val;
}

float3 EvalColorOp(uint op, float4 a1, float4 a2, float4 currentCol, float4 diffuseCol, float4 texCol)
{
    if (op == 2u)  return a1.rgb;                                                // SELECTARG1
    if (op == 3u)  return a2.rgb;                                                // SELECTARG2
    if (op == 4u)  return a1.rgb * a2.rgb;                                       // MODULATE
    if (op == 5u)  return saturate(a1.rgb * a2.rgb * 2.0f);                      // MODULATE2X
    if (op == 6u)  return saturate(a1.rgb * a2.rgb * 4.0f);                      // MODULATE4X
    if (op == 7u)  return saturate(a1.rgb + a2.rgb);                             // ADD
    if (op == 8u)  return saturate(a1.rgb + a2.rgb - 0.5f);                      // ADDSIGNED
    if (op == 9u)  return saturate((a1.rgb + a2.rgb - 0.5f) * 2.0f);             // ADDSIGNED2X
    if (op == 10u) return saturate(a1.rgb - a2.rgb);                             // SUBTRACT
    if (op == 11u) return saturate(a1.rgb + a2.rgb - a1.rgb * a2.rgb);           // ADDSMOOTH
    if (op == 12u) return lerp(a2.rgb, a1.rgb, diffuseCol.a);                    // BLENDDIFFUSEALPHA
    if (op == 13u) return lerp(a2.rgb, a1.rgb, texCol.a);                        // BLENDTEXTUREALPHA
    if (op == 14u) return lerp(a2.rgb, a1.rgb, TextureFactor.a);                 // BLENDFACTORALPHA
    if (op == 15u) return saturate(a1.rgb + (1.0f - texCol.a) * a2.rgb);         // BLENDTEXTUREALPHAPM
    if (op == 16u) return lerp(a2.rgb, a1.rgb, currentCol.a);                    // BLENDCURRENTALPHA
    if (op == 18u) return saturate(a1.rgb + a1.a * a2.rgb);                      // MODULATEALPHA_ADDCOLOR
    if (op == 19u) return saturate(a1.rgb * a2.rgb + a1.a);                      // MODULATECOLOR_ADDALPHA
    if (op == 20u) return saturate((1.0f - a1.a) * a2.rgb + a1.rgb);             // MODULATEINVALPHA_ADDCOLOR
    if (op == 21u) return saturate((1.0f - a1.rgb) * a2.rgb + a1.a);             // MODULATEINVCOLOR_ADDALPHA
    return a1.rgb * a2.rgb;
}

float EvalAlphaOp(uint op, float4 a1, float4 a2, float4 currentCol, float4 diffuseCol, float4 texCol)
{
    if (op == 2u)  return a1.a;
    if (op == 3u)  return a2.a;
    if (op == 4u)  return a1.a * a2.a;
    if (op == 5u)  return saturate(a1.a * a2.a * 2.0f);
    if (op == 6u)  return saturate(a1.a * a2.a * 4.0f);
    if (op == 7u)  return saturate(a1.a + a2.a);
    if (op == 8u)  return saturate(a1.a + a2.a - 0.5f);
    if (op == 9u)  return saturate((a1.a + a2.a - 0.5f) * 2.0f);
    if (op == 10u) return saturate(a1.a - a2.a);
    if (op == 11u) return saturate(a1.a + a2.a - a1.a * a2.a);
    if (op == 12u) return lerp(a2.a, a1.a, diffuseCol.a);
    if (op == 13u) return lerp(a2.a, a1.a, texCol.a);
    if (op == 14u) return lerp(a2.a, a1.a, TextureFactor.a);
    if (op == 15u) return saturate(a1.a + (1.0f - texCol.a) * a2.a);
    if (op == 16u) return lerp(a2.a, a1.a, currentCol.a);
    return a1.a;
}

bool PassesAlphaTest(float alpha, uint func, float refVal)
{
    if (func == 1u) return false;                  // NEVER
    if (func == 2u) return alpha <  refVal;        // LESS
    if (func == 3u) return abs(alpha - refVal) < (0.5f / 255.0f); // EQUAL
    if (func == 4u) return alpha <= refVal;        // LESSEQUAL
    if (func == 5u) return alpha >  refVal;        // GREATER
    if (func == 6u) return abs(alpha - refVal) >= (0.5f / 255.0f); // NOTEQUAL
    if (func == 7u) return alpha >= refVal;        // GREATEREQUAL
    return true;                                   // ALWAYS (8)
}

float4 PSMain(PSInput input) : SV_TARGET
{
    float4 current = input.Diffuse;
    float4 tempCol = float4(0.0f, 0.0f, 0.0f, 0.0f);

    float4 texSample0 = (HasTexture0 != 0u) ? Tex0.Sample(Samp0, input.Tex0.xy) : float4(1.0f, 1.0f, 1.0f, 1.0f);
    float4 texSample1 = (HasTexture1 != 0u) ? Tex1.Sample(Samp1, input.Tex1.xy) : float4(1.0f, 1.0f, 1.0f, 1.0f);

    // Stage 0
    if (TSSColorOp.x != 1u) // D3DTOP_DISABLE = 1
    {
        float4 c1 = ResolveArg(TSSColorArg1.x, current, input.Diffuse, input.Specular, texSample0, tempCol);
        float4 c2 = ResolveArg(TSSColorArg2.x, current, input.Diffuse, input.Specular, texSample0, tempCol);
        float3 resRGB = EvalColorOp(TSSColorOp.x, c1, c2, current, input.Diffuse, texSample0);

        float resA = current.a;
        if (TSSAlphaOp.x != 1u)
        {
            float4 a1 = ResolveArg(TSSAlphaArg1.x, current, input.Diffuse, input.Specular, texSample0, tempCol);
            float4 a2 = ResolveArg(TSSAlphaArg2.x, current, input.Diffuse, input.Specular, texSample0, tempCol);
            resA = EvalAlphaOp(TSSAlphaOp.x, a1, a2, current, input.Diffuse, texSample0);
        }
        current = float4(resRGB, resA);

        // Stage 1 (only runs if stage 0 is enabled)
        if (TSSColorOp.y != 1u)
        {
            float4 c1_1 = ResolveArg(TSSColorArg1.y, current, input.Diffuse, input.Specular, texSample1, tempCol);
            float4 c2_1 = ResolveArg(TSSColorArg2.y, current, input.Diffuse, input.Specular, texSample1, tempCol);
            float3 resRGB1 = EvalColorOp(TSSColorOp.y, c1_1, c2_1, current, input.Diffuse, texSample1);

            float resA1 = current.a;
            if (TSSAlphaOp.y != 1u)
            {
                float4 a1_1 = ResolveArg(TSSAlphaArg1.y, current, input.Diffuse, input.Specular, texSample1, tempCol);
                float4 a2_1 = ResolveArg(TSSAlphaArg2.y, current, input.Diffuse, input.Specular, texSample1, tempCol);
                resA1 = EvalAlphaOp(TSSAlphaOp.y, a1_1, a2_1, current, input.Diffuse, texSample1);
            }
            current = float4(resRGB1, resA1);
        }
    }

    if (SpecularEnablePS != 0u)
    {
        current.rgb = saturate(current.rgb + input.Specular.rgb);
    }

    if (AlphaTestEnable != 0u && (OverrideFlags & 2u) == 0u)
    {
        if (!PassesAlphaTest(current.a, AlphaFunc, AlphaRef))
        {
            clip(-1.0f);
        }
    }

    if (FogEnablePS != 0u && (OverrideFlags & 1u) == 0u && FogModePS != 0u)
    {
        float d = input.FogDepth;
        float fogFactor = 1.0f;
        if (FogModePS == 1u) // EXP
        {
            fogFactor = exp(-FogDensity * d);
        }
        else if (FogModePS == 2u) // EXP2
        {
            float fd = FogDensity * d;
            fogFactor = exp(-(fd * fd));
        }
        else if (FogModePS == 3u) // LINEAR
        {
            fogFactor = saturate((FogEnd - d) / max(FogEnd - FogStart, 1e-5f));
        }
        current.rgb = lerp(FogColor.rgb, current.rgb, saturate(fogFactor));
    }

    current.rgb *= HdrOutputGain;
    return current;
}
