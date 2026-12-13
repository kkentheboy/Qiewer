#include <qiewer_preview/preview_renderer.h>
#include <DirectXMath.h>
#include <DirectXPackedVector.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <cwchar>
#include <limits>
#include <unordered_map>

namespace qiewer::preview {

using namespace DirectX;
using namespace DirectX::PackedVector;
using Microsoft::WRL::ComPtr;

static const char* kModelShader = R"(
cbuffer CB : register(b0) {
    float4x4 viewProj;
    float4x4 lightViewProj;
    float4 cameraPos;
    float4 lightDir;
    float4 baseColorFactor;
    float4 pbrParams;      // metallic roughness ao normalScale
    float4 extraParams;    // heightScale opacity alphaMode alphaCutoff
    float4 texFlags0;      // base normal roughness metallic
    float4 texFlags1;      // ao height opacity environment
    float4 uvOS[7];        // offset.xy scale.xy
    float4 uvRC[7];        // cos(rotation) sin(rotation) texCoord scalar-channel/normalY
    float4 viewParams;      // x advancedColor, y PBR debug view, z UV tiling, w main-light intensity
    float4 environmentParams; // x HDR rotation(rad), y intensity, z displacement scale, w material-preview flag
    float4 sideLight;      // direction toward light.xyz, linear intensity.w
    float4 backLight;
    float4 shadingParams;  // y=Skin subsurface strength
    float4 shadowParams;   // x shadowEnabled, y invShadowSize, z bias, w iblReady
};
Texture2D<float4> baseTex : register(t0);
Texture2D<float4> normalTex : register(t1);
Texture2D<float4> roughTex : register(t2);
Texture2D<float4> metalTex : register(t3);
Texture2D<float4> aoTex : register(t4);
Texture2D<float4> heightTex : register(t5);
Texture2D<float4> opacityTex : register(t6);
Texture2D<float4> envTex : register(t7);
TextureCube<float4> irradianceCube : register(t8);
TextureCube<float4> prefilterCube : register(t9);
Texture2D<float4> brdfLut : register(t10);
Texture2D<float> shadowMap : register(t11);
SamplerState baseSamp : register(s0);
SamplerState normalSamp : register(s1);
SamplerState roughSamp : register(s2);
SamplerState metalSamp : register(s3);
SamplerState aoSamp : register(s4);
SamplerState heightSamp : register(s5);
SamplerState opacitySamp : register(s6);
SamplerState envSamp : register(s7);
SamplerState iblSamp : register(s8);
SamplerState brdfSamp : register(s9);
SamplerComparisonState shadowSamp : register(s10);

struct VSIn { float3 pos:POSITION; float3 normal:NORMAL; float2 uv0:TEXCOORD0; float2 uv1:TEXCOORD1; float4 tangent:TANGENT; };
struct VSOut { float4 pos:SV_POSITION; float3 worldPos:TEXCOORD0; float3 normal:TEXCOORD1; float2 uv0:TEXCOORD2; float2 uv1:TEXCOORD3; float4 tangent:TANGENT; float4 shadowPos:TEXCOORD4; };
float scalarChannelV(float4 v,float ch){if(ch<0.5)return v.r;if(ch<1.5)return v.g;if(ch<2.5)return v.b;return v.a;}
float2 mapUvVertex(VSIn i, int ix) {
    float2 uv = uvRC[ix].z > 0.5 ? i.uv1 : i.uv0;
    float tiling = environmentParams.w > 0.5 ? max(viewParams.z,0.01) : 1.0;
    float2 p = uv * uvOS[ix].zw * tiling;
    float c=uvRC[ix].x, ss=uvRC[ix].y;
    return float2(c*p.x-ss*p.y, ss*p.x+c*p.y) + uvOS[ix].xy;
}
VSOut VSMain(VSIn i) {
    VSOut o; float3 pos=i.pos;
    if(environmentParams.w>0.5 && texFlags1.y>0.5 && environmentParams.z>0.0001){
        float2 uvH=mapUvVertex(i,5);
        float h=scalarChannelV(heightTex.SampleLevel(heightSamp,uvH,0),uvRC[5].w);
        pos += normalize(i.normal) * ((h-0.5)*2.0*environmentParams.z);
    }
    o.pos=mul(float4(pos,1), viewProj); o.worldPos=pos; o.normal=i.normal; o.uv0=i.uv0; o.uv1=i.uv1; o.tangent=i.tangent;
    o.shadowPos=mul(float4(pos,1), lightViewProj);
    return o;
}

static const float PI=3.14159265359;
float2 mapUv(VSOut i, int ix) {
    float2 uv = uvRC[ix].z > 0.5 ? i.uv1 : i.uv0;
    float tiling = environmentParams.w > 0.5 ? max(viewParams.z,0.01) : 1.0;
    float2 p = uv * uvOS[ix].zw * tiling;
    float c=uvRC[ix].x, s=uvRC[ix].y;
    return float2(c*p.x-s*p.y, s*p.x+c*p.y) + uvOS[ix].xy;
}
float3 rotateEnvDir(float3 d) {
    float cs=cos(environmentParams.x), sn=sin(environmentParams.x);
    return normalize(float3(cs*d.x+sn*d.z, d.y, -sn*d.x+cs*d.z));
}
float2 envUv(float3 d) {
    d=rotateEnvDir(d);
    return float2(frac(atan2(d.x,d.z)/(2.0*PI)+0.5), 0.5-asin(clamp(d.y,-1.0,1.0))/PI);
}
float scalarChannel(float4 v,float ch){if(ch<0.5)return v.r;if(ch<1.5)return v.g;if(ch<2.5)return v.b;return v.a;}
float3 srgbToLinear(float3 c){c=saturate(c);float3 lo=c/12.92;float3 hi=pow(max((c+0.055)/1.055,0.0),2.4);return lerp(lo,hi,step(0.04045,c));}
float3 fresnelSchlick(float cosTheta,float3 F0){return F0+(1.0-F0)*pow(saturate(1.0-cosTheta),5.0);}
float3 fresnelSchlickRoughness(float cosTheta,float3 F0,float rough){return F0+(max(float3(1.0-rough,1.0-rough,1.0-rough),F0)-F0)*pow(saturate(1.0-cosTheta),5.0);}
float distributionGGX(float3 N,float3 H,float rough){float a=rough*rough;float a2=a*a;float NdotH=max(dot(N,H),0.0);float N2=NdotH*NdotH;float den=(N2*(a2-1.0)+1.0);return a2/max(PI*den*den,1e-6);}
float geometrySchlickGGX(float NdotV,float rough){float r=rough+1.0;float k=(r*r)/8.0;return NdotV/max(NdotV*(1.0-k)+k,1e-6);}
float geometrySmith(float3 N,float3 V,float3 L,float rough){return geometrySchlickGGX(max(dot(N,V),0.0),rough)*geometrySchlickGGX(max(dot(N,L),0.0),rough);}

float sampleShadowPcf(float4 shadowPos, float3 N, float3 L) {
    if (shadowParams.x < 0.5) return 1.0;
    float3 proj = shadowPos.xyz / max(shadowPos.w, 1e-6);
    float2 uv = float2(proj.x * 0.5 + 0.5, -proj.y * 0.5 + 0.5);
    if (any(uv < 0.001) || any(uv > 0.999) || proj.z <= 0.0 || proj.z >= 1.0) return 1.0;
    float ndotl = max(dot(N, L), 0.0);
    float bias = shadowParams.z * (1.0 + 2.0 * (1.0 - ndotl));
    float depth = proj.z - bias;
    float texel = shadowParams.y;
    float vis = 0.0;
    [unroll]
    for (int dy = -1; dy <= 1; ++dy) {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx) {
            vis += shadowMap.SampleCmpLevelZero(shadowSamp, uv + float2(dx, dy) * texel, depth);
        }
    }
    return lerp(0.18, 1.0, vis / 9.0);
}

float3 directLight(float3 N, float3 V, float3 L, float NdotV,
                   float3 albedo, float3 F0, float metallic, float rough) {
    float NdotL = max(dot(N,L),0.0);
    if (NdotL <= 0.0) return 0.0;
    float3 H = normalize(V+L);
    float3 F = fresnelSchlick(max(dot(H,V),0.0),F0);
    float D = distributionGGX(N,H,rough);
    float G = geometrySmith(N,V,L,rough);
    float3 spec = (D*G*F)/max(4.0*NdotV*NdotL,0.001);
    float3 kd = (1.0-F)*(1.0-metallic);
    return (kd*albedo/PI+spec)*NdotL;
}

float4 PSMain(VSOut i, bool frontFace : SV_IsFrontFace):SV_TARGET {
    float2 uvBase=mapUv(i,0), uvNormal=mapUv(i,1), uvRough=mapUv(i,2), uvMetal=mapUv(i,3), uvAo=mapUv(i,4), uvHeight=mapUv(i,5), uvOpacity=mapUv(i,6);
    float4 base = baseColorFactor;
    if(texFlags0.x>0.5) base *= baseTex.Sample(baseSamp,uvBase);
    float metallic=saturate(pbrParams.x*(texFlags0.w>0.5?scalarChannel(metalTex.Sample(metalSamp,uvMetal),uvRC[3].w):1.0));
    float rough=max(0.025,saturate(pbrParams.y*(texFlags0.z>0.5?scalarChannel(roughTex.Sample(roughSamp,uvRough),uvRC[2].w):1.0)));
    float ao=saturate(pbrParams.z*(texFlags1.x>0.5?scalarChannel(aoTex.Sample(aoSamp,uvAo),uvRC[4].w):1.0));
    if(environmentParams.w>0.5 && viewParams.y>0.5){
        if(viewParams.y<1.5) return float4(saturate(base.rgb),0.0);
        if(viewParams.y<2.5){float3 n=texFlags0.y>0.5?normalTex.Sample(normalSamp,uvNormal).xyz:float3(0.5,0.5,1);return float4(srgbToLinear(n),0.0);}
        if(viewParams.y<3.5)return float4(srgbToLinear(float3(rough,rough,rough)),0.0);
        if(viewParams.y<4.5)return float4(srgbToLinear(float3(ao,ao,ao)),0.0);
        if(viewParams.y<5.5)return float4(srgbToLinear(float3(metallic,metallic,metallic)),0.0);
        float h=texFlags1.y>0.5?scalarChannel(heightTex.Sample(heightSamp,uvHeight),uvRC[5].w):0.5;return float4(srgbToLinear(float3(h,h,h)),0.0);
    }
    float alpha=saturate(base.a*extraParams.y*(texFlags1.z>0.5?scalarChannel(opacityTex.Sample(opacitySamp,uvOpacity),uvRC[6].w):1.0));
    if(extraParams.z>0.5 && extraParams.z<1.5 && alpha<extraParams.w) discard;
    if(extraParams.z<1.5) alpha=1.0;
    else if(alpha<0.003) discard;

    float3 N=normalize(i.normal);
    float3 tangent = i.tangent.xyz - N * dot(N, i.tangent.xyz);
    if (dot(tangent, tangent) < 1e-8) {
        tangent = cross(abs(N.y) < 0.9 ? float3(0,1,0) : float3(1,0,0), N);
    }
    float3 T=normalize(tangent);
    float3 B=normalize(cross(N,T))*i.tangent.w;
    float3 Nt=float3(0,0,1);
    if(texFlags0.y>0.5){Nt=normalTex.Sample(normalSamp,uvNormal).xyz*2.0-1.0;Nt.xy*=pbrParams.w;Nt.y*=uvRC[1].w;Nt=normalize(Nt);}
    if(texFlags1.y>0.5){
        uint hw,hh;heightTex.GetDimensions(hw,hh);float2 texel=1.0/max(float2(hw,hh),float2(1.0,1.0));
        float h0=scalarChannel(heightTex.Sample(heightSamp,uvHeight),uvRC[5].w);float hx=scalarChannel(heightTex.Sample(heightSamp,uvHeight+float2(texel.x,0)),uvRC[5].w);float hy=scalarChannel(heightTex.Sample(heightSamp,uvHeight+float2(0,texel.y)),uvRC[5].w);
        float2 grad=(float2(hx-h0,hy-h0))*extraParams.x*120.0;Nt=normalize(float3(Nt.xy-grad,Nt.z));
    }
    N=normalize(T*Nt.x+B*Nt.y+N*Nt.z);
    // Two-sided surfaces must light their visible back face with the reversed
    // final shading normal, including normal/height-map perturbations.
    if (!frontFace) N = -N;
    float3 V=normalize(cameraPos.xyz-i.worldPos);
    float NdotV=max(dot(N,V),0.0);
    float3 F0=lerp(float3(0.04,0.04,0.04),base.rgb,metallic);
    float3 Lkey = normalize(-lightDir.xyz);
    float keyShadow = sampleShadowPcf(i.shadowPos, N, Lkey);
    float3 color=directLight(N,V,Lkey,NdotV,base.rgb,F0,metallic,rough)
        *3.2*max(viewParams.w,0.0)*keyShadow;
    if(environmentParams.w<0.5) {
        color+=directLight(N,V,sideLight.xyz,NdotV,base.rgb,F0,metallic,rough)*sideLight.w;
        color+=directLight(N,V,backLight.xyz,NdotV,base.rgb,F0,metallic,rough)*backLight.w;
    }
    // Warm wrapped diffuse softens the Skin preset's direct-light terminator.
    // These angular terms are a real-time thin-surface approximation, not volumetric SSS.
    if(shadingParams.y>0.0){
        float skinStrength=saturate(shadingParams.y);
        float nDotL=dot(N,Lkey);
        float wrappedDiffuse=saturate((nDotL+0.62)/1.62);
        float terminatorBand=smoothstep(-0.72,-0.08,nDotL)*(1.0-smoothstep(0.14,0.72,nDotL));
        float3 warmTint=base.rgb*float3(1.28,0.74,0.48);
        color+=warmTint*(0.26*wrappedDiffuse+0.95*terminatorBand)*skinStrength
            *max(viewParams.w,0.0)*lerp(0.62,1.0,keyShadow);
        float backscatter=pow(saturate(-nDotL),0.75)*pow(saturate(dot(N,V)),0.45);
        float3 scatterTint=base.rgb*float3(1.42,0.72,0.50);
        color+=scatterTint*backscatter*skinStrength*2.2*max(viewParams.w,0.0);
    }

    if(texFlags1.w>0.5){
        float3 Fenv=fresnelSchlickRoughness(NdotV,F0,rough);
        float3 kD=(1.0-Fenv)*(1.0-metallic);
        float3 R=reflect(-V,N);
        if(shadowParams.w>0.5){
            float3 rotN=rotateEnvDir(N);
            float3 rotR=rotateEnvDir(R);
            float3 irradiance=irradianceCube.Sample(iblSamp,rotN).rgb;
            float3 prefiltered=prefilterCube.SampleLevel(iblSamp,rotR,rough*4.0).rgb;
            float2 brdf=brdfLut.SampleLevel(brdfSamp,float2(NdotV,rough),0.0).rg;
            color+=(kD*irradiance*base.rgb + prefiltered*(Fenv*brdf.x+brdf.y))*ao*max(environmentParams.y,0.0);
        } else {
            float3 diffEnv=envTex.SampleLevel(envSamp,envUv(N),min(7.0,rough*6.0)).rgb;
            float3 specEnv=envTex.SampleLevel(envSamp,envUv(R),rough*7.0).rgb;
            color+=(kD*base.rgb*diffEnv*0.42 + specEnv*Fenv*0.65)*ao*max(environmentParams.y,0.0);
        }
    } else {
        // Keep the unlit side readable without filling in model cavities.
        // Material preview retains its independently controlled lighting.
        float ambient = environmentParams.w > 0.5
            ? 0.10+0.08*(1.0-rough) : 0.03+0.025*(1.0-rough);
        color+=base.rgb*ambient*ao;
    }
    return float4(max(color,0.0),alpha);
}
)";

static const char* kWireLineShader = R"(
float4 PSMain() : SV_TARGET {
    return float4(0.06, 0.08, 0.11, 0.88);
}
)";

static const char* kShadowShader = R"(
cbuffer ShadowCB : register(b0) {
    float4x4 lightViewProj;
};
struct VSIn { float3 pos:POSITION; float3 normal:NORMAL; float2 uv0:TEXCOORD0; float2 uv1:TEXCOORD1; float4 tangent:TANGENT; };
float4 VSMain(VSIn i) : SV_POSITION {
    return mul(float4(i.pos, 1.0), lightViewProj);
}
)";

static const char* kPostShader = R"(
cbuffer PostCB : register(b0) {
    float4 postParams; // x: scRGB HDR active
};
Texture2D<float4> hdrTex : register(t0);
SamplerState postSamp : register(s0);
struct VSOut { float4 pos:SV_POSITION; float2 uv:TEXCOORD0; };
float3 linearToSrgb(float3 c) {
    c = saturate(c);
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(max(c, 1e-7), 1.0 / 2.4) - 0.055;
    return lerp(lo, hi, step(0.0031308, c));
}
float3 agxDefaultContrastApprox(float3 x) {
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return + 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}
float3 agxTonemapLinear(float3 val) {
    val = max(val, 0.0);
    const float3x3 agxMat = float3x3(
        0.842479062253094,  0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772,  0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const float3x3 agxMatInv = float3x3(
         1.19687900512017,   -0.0528968517574562, -0.0529716355144438,
        -0.0980208811401368,  1.15190312990417,   -0.0980434501171241,
        -0.0990297440797205, -0.0989611768448433,  1.15107367264116);
    val = mul(val, agxMat);
    val = clamp(log2(max(val, 1e-10)), -12.47393, 4.026069);
    val = (val - (-12.47393)) / (4.026069 - (-12.47393));
    val = agxDefaultContrastApprox(val);
    val = mul(val, agxMatInv);
    return pow(saturate(val), 2.2);
}
float4 PSMain(VSOut i) : SV_TARGET {
    float4 hdr = hdrTex.Sample(postSamp, i.uv);
    float3 lin = max(hdr.rgb, 0.0);
    if (postParams.x > 0.5) {
        return float4(min(lin, 12.5), 1.0);
    }
    float3 sceneLin = agxTonemapLinear(lin);
    float3 uiLin = saturate(lin);
    float3 srgb = linearToSrgb(lerp(uiLin, sceneLin, saturate(hdr.a)));
    float noise = frac(52.9829189 * frac(dot(floor(i.pos.xy), float2(0.06711056, 0.00583715))));
    srgb = saturate(srgb + (noise - 0.5) / 255.0);
    return float4(srgb, 1.0);
}
)";

static const char* kDepthResolveShader = R"(
Texture2DMS<float> msDepth : register(t0);
struct VSOut { float4 pos:SV_POSITION; float2 uv:TEXCOORD0; };
float PSMain(VSOut i) : SV_TARGET {
    return msDepth.Load(int2(i.pos.xy), 0);
}
)";

static const char* kIblShader = R"(
cbuffer IblCB : register(b0) {
    float4 iblParams; // x: faceIndex, y: roughness, z: envWidth, w: envHeight
};
Texture2D<float4> envTex : register(t0);
SamplerState envSamp : register(s0);
struct VSOut { float4 pos:SV_POSITION; float2 uv:TEXCOORD0; };
static const float PI = 3.14159265359;

float3 cubeDir(uint face, float2 uv) {
    float2 p = uv * 2.0 - 1.0;
    float u = p.x, v = p.y;
    if (face == 0u) return normalize(float3( 1.0, -v, -u));
    if (face == 1u) return normalize(float3(-1.0, -v,  u));
    if (face == 2u) return normalize(float3(   u,  1.0,  v));
    if (face == 3u) return normalize(float3(   u, -1.0, -v));
    if (face == 4u) return normalize(float3(   u, -v,  1.0));
    return normalize(float3(-u, -v, -1.0));
}
float2 dirToEquirect(float3 d) {
    d = normalize(d);
    return float2(frac(atan2(d.x, d.z) / (2.0 * PI) + 0.5), 0.5 - asin(clamp(d.y, -1.0, 1.0)) / PI);
}
float radicalInverseVdC(uint bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10;
}
float2 hammersley(uint i, uint N) {
    return float2(float(i) / float(N), radicalInverseVdC(i));
}
float3 importanceSampleGGX(float2 Xi, float3 N, float roughness) {
    float a = roughness * roughness;
    float phi = 2.0 * PI * Xi.x;
    float cosTheta = sqrt((1.0 - Xi.y) / max(1.0 + (a * a - 1.0) * Xi.y, 1e-6));
    float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));
    float3 H = float3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
    float3 up = abs(N.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    float3 tangent = normalize(cross(up, N));
    float3 bitangent = cross(N, tangent);
    return normalize(tangent * H.x + bitangent * H.y + N * H.z);
}
float geomSchlickIbl(float NdotV, float rough) {
    float a = rough;
    float k = (a * a) * 0.5;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-6);
}
float geomSmithIbl(float3 N, float3 V, float3 L, float rough) {
    return geomSchlickIbl(max(dot(N, V), 0.0), rough) * geomSchlickIbl(max(dot(N, L), 0.0), rough);
}

float4 IrradiancePS(VSOut i) : SV_TARGET {
    float3 N = cubeDir((uint)iblParams.x, i.uv);
    float3 up = abs(N.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(0.0, 0.0, 1.0);
    float3 right = normalize(cross(up, N));
    up = normalize(cross(N, right));
    float3 irradiance = float3(0.0, 0.0, 0.0);
    float sampleCount = 0.0;
    const float deltaPhi = 0.15;
    const float deltaTheta = 0.12;
    for (float phi = 0.0; phi < 2.0 * PI; phi += deltaPhi) {
        for (float theta = 0.0; theta < 0.5 * PI; theta += deltaTheta) {
            float st = sin(theta), ct = cos(theta);
            float3 tangentSample = float3(st * cos(phi), st * sin(phi), ct);
            float3 sampleVec = tangentSample.x * right + tangentSample.y * up + tangentSample.z * N;
            float3 rad = min(max(envTex.SampleLevel(envSamp, dirToEquirect(sampleVec), 2.0).rgb, 0.0), 64.0);
            irradiance += rad * ct * st;
            sampleCount += 1.0;
        }
    }
    irradiance = PI * irradiance / max(sampleCount, 1.0);
    return float4(irradiance, 1.0);
}

float4 PrefilterPS(VSOut i) : SV_TARGET {
    float3 N = cubeDir((uint)iblParams.x, i.uv);
    float3 R = N;
    float3 V = R;
    float roughness = clamp(iblParams.y, 0.02, 1.0);
    const uint kSamples = 64u;
    float totalWeight = 0.0;
    float3 prefiltered = float3(0.0, 0.0, 0.0);
    float envRes = max(iblParams.z, 64.0);
    float saTexel = 4.0 * PI / max(6.0 * envRes * envRes * 0.25, 1.0);
    for (uint s = 0u; s < kSamples; ++s) {
        float2 Xi = hammersley(s, kSamples);
        float3 H = importanceSampleGGX(Xi, N, roughness);
        float3 L = normalize(2.0 * dot(V, H) * H - V);
        float NdotL = max(dot(N, L), 0.0);
        if (NdotL > 0.0) {
            float NdotH = max(dot(N, H), 0.0);
            float HdotV = max(dot(H, V), 0.0);
            float a = roughness * roughness;
            float a2 = a * a;
            float den = (NdotH * NdotH * (a2 - 1.0) + 1.0);
            float D = a2 / max(PI * den * den, 1e-6);
            float pdf = max(D * NdotH / max(4.0 * HdotV, 1e-4), 1e-5);
            float saSample = 1.0 / (float(kSamples) * pdf);
            float mipLevel = roughness <= 0.03 ? 0.0 : clamp(0.5 * log2(saSample / saTexel), 0.0, 7.0);
            float3 rad = min(max(envTex.SampleLevel(envSamp, dirToEquirect(L), mipLevel).rgb, 0.0), 64.0);
            prefiltered += rad * NdotL;
            totalWeight += NdotL;
        }
    }
    prefiltered /= max(totalWeight, 1e-4);
    return float4(prefiltered, 1.0);
}

float4 BrdfPS(VSOut i) : SV_TARGET {
    float NdotV = max(i.uv.x, 1e-4);
    float roughness = clamp(i.uv.y, 0.02, 1.0);
    float3 V = float3(sqrt(max(1.0 - NdotV * NdotV, 0.0)), 0.0, NdotV);
    float A = 0.0;
    float B = 0.0;
    float3 N = float3(0.0, 0.0, 1.0);
    const uint kSamples = 128u;
    for (uint s = 0u; s < kSamples; ++s) {
        float2 Xi = hammersley(s, kSamples);
        float3 H = importanceSampleGGX(Xi, N, roughness);
        float3 L = normalize(2.0 * dot(V, H) * H - V);
        float NdotL = max(L.z, 0.0);
        float NdotH = max(H.z, 0.0);
        float VdotH = max(dot(V, H), 0.0);
        if (NdotL > 0.0) {
            float G = geomSmithIbl(N, V, L, roughness);
            float G_Vis = (G * VdotH) / max(NdotH * NdotV, 1e-5);
            float Fc = pow(1.0 - VdotH, 5.0);
            A += (1.0 - Fc) * G_Vis;
            B += Fc * G_Vis;
        }
    }
    return float4(A / float(kSamples), B / float(kSamples), 0.0, 1.0);
}
)";

static const char* kImageShader = R"(
cbuffer CB : register(b0) {
    float4 params0; // yaw pitch fovRadians gainEV (environment background only; 0 for file preview)
    float4 params1; // screenAspect imageAspect mode imageHeight
    float4 params2; // x: HDR(1)/LDR(0), y: 2D zoom, zw: 2D source pan
    float4 params3; // background mode/custom RGB, or an explicit flat image rectangle in pixels
    float4 params4; // x: scRGB output active, y: flat canvas gray, z: explicit flat rectangle active, w: roll
    float4 params5; // x: linear HDR intermediate target active (3D MSAA pass)
};
Texture2D<float4> tex0 : register(t0);
SamplerState samp0 : register(s0);
struct VSOut { float4 pos:SV_POSITION; float2 uv:TEXCOORD0; };
VSOut VSMain(uint id:SV_VertexID) {
    VSOut o; float2 p=float2((id<<1)&2, id&2); o.uv=p; o.pos=float4(p*float2(2,-2)+float2(-1,1),0,1); return o;
}
float3 linearToSrgb(float3 c) {
    c = saturate(c);
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(max(c, 1e-7), 1.0 / 2.4) - 0.055;
    return lerp(lo, hi, step(0.0031308, c));
}
float3 srgbToLinear(float3 c) {
    c = saturate(c);
    float3 lo = c / 12.92;
    float3 hi = pow(max((c + 0.055) / 1.055, 0.0), 2.4);
    return lerp(lo, hi, step(0.04045, c));
}
float3 agxDefaultContrastApprox(float3 x) {
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return + 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}
float3 agxTonemapLinear(float3 val) {
    val = max(val, 0.0);
    const float3x3 agxMat = float3x3(
        0.842479062253094,  0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772,  0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const float3x3 agxMatInv = float3x3(
         1.19687900512017,   -0.0528968517574562, -0.0529716355144438,
        -0.0980208811401368,  1.15190312990417,   -0.0980434501171241,
        -0.0990297440797205, -0.0989611768448433,  1.15107367264116);
    val = mul(val, agxMat);
    val = clamp(log2(max(val, 1e-10)), -12.47393, 4.026069);
    val = (val - (-12.47393)) / (4.026069 - (-12.47393));
    val = agxDefaultContrastApprox(val);
    val = mul(val, agxMatInv);
    return pow(saturate(val), 2.2);
}
float ignDither(float2 posXY) {
    return (frac(52.9829189 * frac(dot(floor(posXY), float2(0.06711056, 0.00583715)))) - 0.5) / 255.0;
}
float4 present(float3 c, float2 posXY) {
    c = max(c, 0.0) * exp2(params0.w);
    if (params5.x > 0.5) {
        return float4(c, 1.0);
    }
    if (params4.x > 0.5) {
        return float4(params2.x > 0.5 ? min(c, 12.5) : saturate(c), 1.0);
    }
    float3 outLin = params2.x > 0.5 ? agxTonemapLinear(c) : saturate(c);
    float3 srgb = saturate(linearToSrgb(outLin) + ignDither(posXY));
    return float4(srgb, 1.0);
}
float4 backgroundPresent(float3 srgbColor, float2 posXY) {
    if (params5.x > 0.5) {
        return float4(srgbToLinear(srgbColor), 0.0);
    }
    if (params4.x > 0.5) return float4(srgbToLinear(srgbColor), 1.0);
    return float4(saturate(srgbColor + ignDither(posXY)), 1.0);
}
float3 rotX(float3 v,float a){float s=sin(a),c=cos(a);return float3(v.x,c*v.y-s*v.z,s*v.y+c*v.z);}
float3 rotY(float3 v,float a){float s=sin(a),c=cos(a);return float3(c*v.x+s*v.z,v.y,-s*v.x+c*v.z);}
float3 rotZ(float3 v,float a){float s=sin(a),c=cos(a);return float3(c*v.x-s*v.y,s*v.x+c*v.y,v.z);}
float4 PSMain(VSOut i):SV_TARGET {
    float screenAspect=params1.x, imageAspect=params1.y, mode=params1.z;
    if(mode>1.5){
        if(params3.x<0.5){
            float v=lerp(0.095,0.008,saturate(i.uv.y));
            return backgroundPresent(v.xxx, i.pos.xy);
        }
        if(params3.x<1.5)return backgroundPresent(float3(0.82,0.82,0.82), i.pos.xy);
        if(params3.x<2.5){float c=fmod(floor(i.uv.x*18.0)+floor(i.uv.y*18.0),2.0);float v=lerp(0.20,0.34,c);return backgroundPresent(v.xxx, i.pos.xy);}
        return backgroundPresent(params3.yzw, i.pos.xy);
    }
    if (mode < 0.5) {
        float2 p=i.uv*2.0-1.0; if(screenAspect>imageAspect) p.x*=screenAspect/imageAspect; else p.y*=imageAspect/screenAspect;
        p = p / max(params2.y,0.01) + params2.zw;
        float2 uv=p*0.5+0.5;
        if(params4.z>0.5) uv=(i.pos.xy-params3.xy)/params3.zw;
        if(any(uv<0.0)||any(uv>1.0)) return backgroundPresent(params4.yyy, i.pos.xy);
        return present(tex0.Sample(samp0,uv).rgb, i.pos.xy);
    }
    float2 ndc=i.uv*2.0-1.0; float t=tan(params0.z*0.5); float3 d=normalize(float3(ndc.x*screenAspect*t,-ndc.y*t,1.0));
    d=rotZ(d,-params4.w); d=rotX(d,params0.y); d=rotY(d,params0.x); const float PI=3.14159265359;
    float2 uv; uv.x=frac(atan2(d.x,d.z)/(2.0*PI)+0.5); uv.y=0.5-asin(clamp(d.y,-1.0,1.0))/PI;
    float halfTexel=0.5/max(params1.w,1.0);uv.y=clamp(uv.y,halfTexel,1.0-halfTexel);
    float2 ddxUv = ddx(uv);
    float2 ddyUv = ddy(uv);
    ddxUv.x = ddxUv.x - round(ddxUv.x);
    ddyUv.x = ddyUv.x - round(ddyUv.x);
    return present(tex0.SampleGrad(samp0, uv, ddxUv, ddyUv).rgb, i.pos.xy);
}
)";

struct ModelCB {
    XMFLOAT4X4 viewProj;
    XMFLOAT4X4 lightViewProj;
    XMFLOAT4 cameraPos;
    XMFLOAT4 lightDir;
    XMFLOAT4 baseColorFactor;
    XMFLOAT4 pbrParams;
    XMFLOAT4 extraParams;
    XMFLOAT4 texFlags0;
    XMFLOAT4 texFlags1;
    XMFLOAT4 uvOS[7];
    XMFLOAT4 uvRC[7];
    XMFLOAT4 viewParams;
    XMFLOAT4 environmentParams;
    XMFLOAT4 sideLight;
    XMFLOAT4 backLight;
    XMFLOAT4 shadingParams;
    XMFLOAT4 shadowParams;
};
struct ShadowCB { XMFLOAT4X4 lightViewProj; };
struct PostCB { XMFLOAT4 postParams; };
struct IblCB { XMFLOAT4 iblParams; };
struct ImageCB { XMFLOAT4 params0; XMFLOAT4 params1; XMFLOAT4 params2; XMFLOAT4 params3; XMFLOAT4 params4; XMFLOAT4 params5; };

static bool Compile(const char* src,const char* entry,const char* target,ComPtr<ID3DBlob>& blob,std::wstring& error){
    ComPtr<ID3DBlob> err;UINT flags=D3DCOMPILE_ENABLE_STRICTNESS;
#ifdef _DEBUG
    flags|=D3DCOMPILE_DEBUG;
#endif
    HRESULT hr=D3DCompile(src,strlen(src),nullptr,nullptr,nullptr,entry,target,flags,0,&blob,&err);
    if(FAILED(hr)){std::string s=err?std::string((const char*)err->GetBufferPointer(),err->GetBufferSize()):"shader compile failed";error.assign(s.begin(),s.end());return false;}return true;
}

static D3D11_TEXTURE_ADDRESS_MODE AddressMode(TextureWrap w){
    switch(w){case TextureWrap::Clamp:return D3D11_TEXTURE_ADDRESS_CLAMP;case TextureWrap::Mirror:return D3D11_TEXTURE_ADDRESS_MIRROR;default:return D3D11_TEXTURE_ADDRESS_WRAP;}
}

static bool HostMonitorUsesAdvancedColor(HWND hwnd){
    const HMONITOR monitor=MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST);
    if(!monitor)return false;
    ComPtr<IDXGIFactory1> factory;
    if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))||!factory)return false;
    for(UINT adapterIndex=0;;++adapterIndex){
        ComPtr<IDXGIAdapter1> adapter;
        if(factory->EnumAdapters1(adapterIndex,&adapter)==DXGI_ERROR_NOT_FOUND)break;
        if(!adapter)continue;
        for(UINT outputIndex=0;;++outputIndex){
            ComPtr<IDXGIOutput> output;
            if(adapter->EnumOutputs(outputIndex,&output)==DXGI_ERROR_NOT_FOUND)break;
            if(!output)continue;
            DXGI_OUTPUT_DESC desc{};
            if(FAILED(output->GetDesc(&desc))||desc.Monitor!=monitor)continue;
            ComPtr<IDXGIOutput6> output6;
            if(FAILED(output.As(&output6))||!output6)return false;
            DXGI_OUTPUT_DESC1 desc1{};
            if(FAILED(output6->GetDesc1(&desc1)))return false;
            return desc1.BitsPerColor>=10 &&
                (desc1.ColorSpace==DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ||
                 desc1.ColorSpace==DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
        }
    }
    return false;
}

bool D3D11PreviewRenderer::ConfigureOutputColorSpace(bool advancedColorRequested){
    advancedColorOutput_=false;
    if(!swap_)return false;
    ComPtr<IDXGISwapChain3> swap3;
    if(FAILED(swap_.As(&swap3))||!swap3)return !advancedColorRequested;
    const DXGI_COLOR_SPACE_TYPE requested=advancedColorRequested
        ?DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709
        :DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    UINT support=0u;
    if(FAILED(swap3->CheckColorSpaceSupport(requested,&support)) || !(support&DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT))
        return !advancedColorRequested;
    if(FAILED(swap3->SetColorSpace1(requested)))return !advancedColorRequested;
    advancedColorOutput_=advancedColorRequested;
    return true;
}

bool D3D11PreviewRenderer::Initialize(NativeSurfaceHandle surface,std::wstring& error){hostSurface_=surface;HWND hwnd=reinterpret_cast<HWND>(surface);if(!hwnd){error=L"PreviewCore: host surface is null.";return false;}if(!CreateDevice(surface,error))return false;if(!CreateShaders(error))return false;RECT rc{};GetClientRect(hwnd,&rc);Resize(std::max<LONG>(1,rc.right),std::max<LONG>(1,rc.bottom));return true;}

bool D3D11PreviewRenderer::CreateDevice(void* surface,std::wstring& error){HWND hwnd=reinterpret_cast<HWND>(surface);
    const bool advancedColorRequested=HostMonitorUsesAdvancedColor(hwnd);
    DXGI_SWAP_CHAIN_DESC sd{};sd.BufferCount=2;sd.BufferDesc.Format=advancedColorRequested?DXGI_FORMAT_R16G16B16A16_FLOAT:DXGI_FORMAT_R8G8B8A8_UNORM;sd.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;sd.OutputWindow=hwnd;sd.SampleDesc.Count=1;sd.Windowed=TRUE;sd.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
    D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL level11Only[]={D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL got{};
    bool usedWarp=false;
    auto createDevice=[&](D3D_DRIVER_TYPE driver,const D3D_FEATURE_LEVEL* requested,UINT count){
        swap_.Reset();device_.Reset();ctx_.Reset();
        return D3D11CreateDeviceAndSwapChain(nullptr,driver,nullptr,0,requested,count,D3D11_SDK_VERSION,&sd,&swap_,&device_,&got,&ctx_);
    };
    auto createBestDevice=[&](){
        usedWarp=false;
        HRESULT result=createDevice(D3D_DRIVER_TYPE_HARDWARE,levels,2);
        if(result==E_INVALIDARG)result=createDevice(D3D_DRIVER_TYPE_HARDWARE,level11Only,1);
        if(FAILED(result)){
            usedWarp=true;
            result=createDevice(D3D_DRIVER_TYPE_WARP,levels,2);
            if(result==E_INVALIDARG)result=createDevice(D3D_DRIVER_TYPE_WARP,level11Only,1);
        }
        return result;
    };
    HRESULT hr=createBestDevice();
    if(SUCCEEDED(hr) && advancedColorRequested && !ConfigureOutputColorSpace(true)){
        sd.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        hr=createBestDevice();
    }
    if(FAILED(hr)){error=L"D3D11 硬件与 WARP 设备都创建失败。";return false;}
    swapFormat_=sd.BufferDesc.Format;
    if(swapFormat_==DXGI_FORMAT_R16G16B16A16_FLOAT){
        if(!advancedColorOutput_&&!ConfigureOutputColorSpace(true)){error=L"Advanced Color swap chain 配置失败。";return false;}
    }else{ConfigureOutputColorSpace(false);}
    return InitializeCommonStates(usedWarp,error);
}

bool D3D11PreviewRenderer::InitializeCommonStates(bool isWarp,std::wstring& error){
    isWarp_=isWarp;
    if(!isWarp_ && device_){
        ComPtr<IDXGIDevice> dxgiDevice;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC desc{};
        if(SUCCEEDED(device_.As(&dxgiDevice)) && dxgiDevice &&
           SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) && adapter &&
           SUCCEEDED(adapter->GetDesc(&desc))){
            if(desc.VendorId==0x1414u && desc.DeviceId==0x8cu) isWarp_=true;
        }
    }
    msaaSamples_=1u;
    if(!isWarp_ && device_){
        for(UINT candidate : {4u, 2u}){
            UINT colorQ=0u, depthQ=0u;
            if(SUCCEEDED(device_->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT,candidate,&colorQ)) && colorQ>0u &&
               SUCCEEDED(device_->CheckMultisampleQualityLevels(DXGI_FORMAT_R32_TYPELESS,candidate,&depthQ)) && depthQ>0u){
                msaaSamples_=candidate;
                break;
            }
        }
    }
    shadowMapSize_=isWarp_?1024u:2048u;

    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;rd.MultisampleEnable=(msaaSamples_>1u)?TRUE:FALSE;
    if(FAILED(device_->CreateRasterizerState(&rd,&raster_))){error=L"创建双面 RasterizerState 失败。";return false;}
    rd.CullMode=D3D11_CULL_BACK;
    if(FAILED(device_->CreateRasterizerState(&rd,&rasterCull_))){error=L"创建背面剔除 RasterizerState 失败。";return false;}
    rd.FillMode=D3D11_FILL_WIREFRAME;rd.CullMode=D3D11_CULL_NONE;
    if(FAILED(device_->CreateRasterizerState(&rd,&wireRaster_))){error=L"创建线框 RasterizerState 失败。";return false;}
    rd.CullMode=D3D11_CULL_BACK;
    if(FAILED(device_->CreateRasterizerState(&rd,&wireRasterCull_))){error=L"创建线框背面剔除 RasterizerState 失败。";return false;}
    rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthBias=2;rd.SlopeScaledDepthBias=1.5f;rd.DepthBiasClamp=0.005f;
    if(FAILED(device_->CreateRasterizerState(&rd,&wireSolidRaster_))){error=L"创建实体线框偏移 RasterizerState 失败。";return false;}
    rd.CullMode=D3D11_CULL_BACK;
    if(FAILED(device_->CreateRasterizerState(&rd,&wireSolidRasterCull_))){error=L"创建实体线框背面偏移 RasterizerState 失败。";return false;}
    D3D11_RASTERIZER_DESC srd{};srd.FillMode=D3D11_FILL_SOLID;srd.CullMode=D3D11_CULL_NONE;srd.DepthClipEnable=TRUE;srd.DepthBias=1500;srd.SlopeScaledDepthBias=2.0f;srd.DepthBiasClamp=0.01f;
    if(FAILED(device_->CreateRasterizerState(&srd,&shadowRaster_))){error=L"创建阴影 RasterizerState 失败。";return false;}

    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;dd.DepthFunc=D3D11_COMPARISON_LESS;
    if(FAILED(device_->CreateDepthStencilState(&dd,&depthWriteState_))){error=L"创建 DepthState 失败。";return false;}
    dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    if(FAILED(device_->CreateDepthStencilState(&dd,&depthReadState_))){error=L"创建透明 DepthState 失败。";return false;}
    dd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
    if(FAILED(device_->CreateDepthStencilState(&dd,&depthReadLeState_))){error=L"创建线框 DepthState 失败。";return false;}

    D3D11_BLEND_DESC bl{};bl.RenderTarget[0].BlendEnable=TRUE;bl.RenderTarget[0].SrcBlend=D3D11_BLEND_SRC_ALPHA;bl.RenderTarget[0].DestBlend=D3D11_BLEND_INV_SRC_ALPHA;bl.RenderTarget[0].BlendOp=D3D11_BLEND_OP_ADD;bl.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ONE;bl.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;bl.RenderTarget[0].BlendOpAlpha=D3D11_BLEND_OP_ADD;bl.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    if(FAILED(device_->CreateBlendState(&bl,&alphaBlendState_))){error=L"创建透明 BlendState 失败。";return false;}

    for(int f=0;f<2;++f)for(int u=0;u<3;++u)for(int v=0;v<3;++v){
        D3D11_SAMPLER_DESC ss{};ss.Filter=f==0?D3D11_FILTER_ANISOTROPIC:D3D11_FILTER_MIN_MAG_MIP_POINT;
        ss.AddressU=AddressMode((TextureWrap)u);ss.AddressV=AddressMode((TextureWrap)v);ss.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        ss.MaxAnisotropy=f==0?8:1;ss.MaxLOD=D3D11_FLOAT32_MAX;
        if(FAILED(device_->CreateSamplerState(&ss,&materialSamplers_[(size_t)f*9u+(size_t)u*3u+(size_t)v]))){error=L"创建材质采样器失败。";return false;}
    }
    D3D11_SAMPLER_DESC es{};es.Filter=D3D11_FILTER_ANISOTROPIC;es.AddressU=D3D11_TEXTURE_ADDRESS_WRAP;es.AddressV=D3D11_TEXTURE_ADDRESS_CLAMP;es.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;es.MaxAnisotropy=8;es.MaxLOD=D3D11_FLOAT32_MAX;
    if(FAILED(device_->CreateSamplerState(&es,&environmentSampler_))){error=L"创建环境采样器失败。";return false;}

    D3D11_SAMPLER_DESC ls{};ls.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;ls.AddressU=D3D11_TEXTURE_ADDRESS_CLAMP;ls.AddressV=D3D11_TEXTURE_ADDRESS_CLAMP;ls.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;ls.MaxLOD=D3D11_FLOAT32_MAX;
    if(FAILED(device_->CreateSamplerState(&ls,&linearClampSampler_))){error=L"创建后处理采样器失败。";return false;}
    if(FAILED(device_->CreateSamplerState(&ls,&iblSampler_))){error=L"创建 IBL 采样器失败。";return false;}

    D3D11_SAMPLER_DESC cs{};cs.Filter=D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;cs.AddressU=D3D11_TEXTURE_ADDRESS_BORDER;cs.AddressV=D3D11_TEXTURE_ADDRESS_BORDER;cs.AddressW=D3D11_TEXTURE_ADDRESS_BORDER;
    cs.BorderColor[0]=cs.BorderColor[1]=cs.BorderColor[2]=cs.BorderColor[3]=1.0f;
    cs.ComparisonFunc=D3D11_COMPARISON_LESS_EQUAL;cs.MaxLOD=D3D11_FLOAT32_MAX;
    if(FAILED(device_->CreateSamplerState(&cs,&shadowSampler_))){error=L"创建阴影采样器失败。";return false;}

    // Create directional key-light shadow map once per device.
    shadowMap_.Reset();shadowDsv_.Reset();shadowSrv_.Reset();
    D3D11_TEXTURE2D_DESC smd{};smd.Width=shadowMapSize_;smd.Height=shadowMapSize_;smd.MipLevels=1;smd.ArraySize=1;
    smd.Format=DXGI_FORMAT_R32_TYPELESS;smd.SampleDesc.Count=1;smd.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
    if(SUCCEEDED(device_->CreateTexture2D(&smd,nullptr,&shadowMap_))){
        D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{};dsvd.Format=DXGI_FORMAT_D32_FLOAT;dsvd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};srvd.Format=DXGI_FORMAT_R32_FLOAT;srvd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srvd.Texture2D.MipLevels=1;
        if(FAILED(device_->CreateDepthStencilView(shadowMap_.Get(),&dsvd,&shadowDsv_)) ||
           FAILED(device_->CreateShaderResourceView(shadowMap_.Get(),&srvd,&shadowSrv_))){
            shadowMap_.Reset();shadowDsv_.Reset();shadowSrv_.Reset();
        }
    }
    return true;
}

bool D3D11PreviewRenderer::CreateShaders(std::wstring& error){
    ComPtr<ID3DBlob> vs,ps;
    if(!Compile(kModelShader,"VSMain","vs_5_0",vs,error)||!Compile(kModelShader,"PSMain","ps_5_0",ps,error))return false;
    if(FAILED(device_->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&modelVS_))||FAILED(device_->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&modelPS_))){error=L"创建 PBR Shader 失败。";return false;}
    ps.Reset();
    if(!Compile(kWireLineShader,"PSMain","ps_5_0",ps,error))return false;
    if(FAILED(device_->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&wireLinePS_))){error=L"创建四边线框 Shader 失败。";return false;}
    D3D11_INPUT_ELEMENT_DESC il[]={{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},{"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},{"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},{"TEXCOORD",1,DXGI_FORMAT_R32G32_FLOAT,0,32,D3D11_INPUT_PER_VERTEX_DATA,0},{"TANGENT",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,40,D3D11_INPUT_PER_VERTEX_DATA,0}};
    if(FAILED(device_->CreateInputLayout(il,5,vs->GetBufferPointer(),vs->GetBufferSize(),&modelLayout_))){error=L"创建模型 InputLayout 失败。";return false;}
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(ModelCB);bd.Usage=D3D11_USAGE_DYNAMIC;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    if(FAILED(device_->CreateBuffer(&bd,nullptr,&modelCB_))){error=L"创建模型常量缓冲失败。";return false;}

    vs.Reset();ps.Reset();
    if(!Compile(kImageShader,"VSMain","vs_5_0",vs,error)||!Compile(kImageShader,"PSMain","ps_5_0",ps,error))return false;
    if(FAILED(device_->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&imageVS_))||FAILED(device_->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&imagePS_))){error=L"创建 EXR Shader 失败。";return false;}
    bd.ByteWidth=sizeof(ImageCB);if(FAILED(device_->CreateBuffer(&bd,nullptr,&imageCB_))){error=L"创建 EXR 常量缓冲失败。";return false;}

    vs.Reset();ps.Reset();
    if(!Compile(kShadowShader,"VSMain","vs_5_0",vs,error))return false;
    if(FAILED(device_->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&shadowVS_))){error=L"创建阴影 Shader 失败。";return false;}
    bd.ByteWidth=sizeof(ShadowCB);if(FAILED(device_->CreateBuffer(&bd,nullptr,&shadowCB_))){error=L"创建阴影常量缓冲失败。";return false;}

    ps.Reset();
    if(!Compile(kPostShader,"PSMain","ps_5_0",ps,error))return false;
    if(FAILED(device_->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&postPS_))){error=L"创建后处理 Shader 失败。";return false;}
    bd.ByteWidth=sizeof(PostCB);if(FAILED(device_->CreateBuffer(&bd,nullptr,&postCB_))){error=L"创建后处理常量缓冲失败。";return false;}

    ps.Reset();
    if(!Compile(kDepthResolveShader,"PSMain","ps_5_0",ps,error))return false;
    if(FAILED(device_->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&depthResolvePS_))){error=L"创建深度解析 Shader 失败。";return false;}

    ps.Reset();
    if(!Compile(kIblShader,"IrradiancePS","ps_5_0",ps,error))return false;
    if(FAILED(device_->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&iblIrradiancePS_))){error=L"创建 IBL 漫反射 Shader 失败。";return false;}
    ps.Reset();
    if(!Compile(kIblShader,"PrefilterPS","ps_5_0",ps,error))return false;
    if(FAILED(device_->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&iblPrefilterPS_))){error=L"创建 IBL 镜面 Shader 失败。";return false;}
    ps.Reset();
    if(!Compile(kIblShader,"BrdfPS","ps_5_0",ps,error))return false;
    if(FAILED(device_->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&iblBrdfPS_))){error=L"创建 IBL BRDF Shader 失败。";return false;}
    bd.ByteWidth=sizeof(IblCB);if(FAILED(device_->CreateBuffer(&bd,nullptr,&iblCB_))){error=L"创建 IBL 常量缓冲失败。";return false;}

    return BakeBrdfLut(error);
}

bool D3D11PreviewRenderer::BakeBrdfLut(std::wstring& error){
    brdfLutTex_.Reset();brdfLutSrv_.Reset();
    if(!device_||!ctx_||!imageVS_||!iblBrdfPS_)return true;
    constexpr UINT kSize=256u;
    D3D11_TEXTURE2D_DESC td{};td.Width=kSize;td.Height=kSize;td.MipLevels=1;td.ArraySize=1;
    td.Format=DXGI_FORMAT_R16G16_FLOAT;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_DEFAULT;
    td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    if(FAILED(device_->CreateTexture2D(&td,nullptr,&brdfLutTex_))){error=L"创建 BRDF LUT 失败。";return false;}
    ComPtr<ID3D11RenderTargetView> lutRtv;
    if(FAILED(device_->CreateRenderTargetView(brdfLutTex_.Get(),nullptr,&lutRtv))||
       FAILED(device_->CreateShaderResourceView(brdfLutTex_.Get(),nullptr,&brdfLutSrv_))){
        brdfLutTex_.Reset();brdfLutSrv_.Reset();error=L"创建 BRDF LUT 视图失败。";return false;
    }
    D3D11_VIEWPORT vp{};vp.Width=(float)kSize;vp.Height=(float)kSize;vp.MinDepth=0;vp.MaxDepth=1;
    ctx_->OMSetRenderTargets(1,lutRtv.GetAddressOf(),nullptr);
    ctx_->OMSetDepthStencilState(nullptr,0);
    ctx_->OMSetBlendState(nullptr,nullptr,0xffffffff);
    ctx_->RSSetViewports(1,&vp);
    ctx_->RSSetState(raster_.Get());
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(imageVS_.Get(),nullptr,0);
    ctx_->PSSetShader(iblBrdfPS_.Get(),nullptr,0);
    ctx_->Draw(3,0);
    ctx_->OMSetRenderTargets(0,nullptr,nullptr);
    return true;
}

void D3D11PreviewRenderer::BakeEnvironmentIbl(){
    irradianceSrv_.Reset();irradianceTex_.Reset();
    prefilterSrv_.Reset();prefilterTex_.Reset();
    if(!device_||!ctx_||!envSRV_||!imageVS_||!iblIrradiancePS_||!iblPrefilterPS_||!iblCB_)return;

    const UINT irrSize=isWarp_?16u:32u;
    const UINT prefSize=isWarp_?64u:128u;
    constexpr UINT kPrefMips=5u;

    D3D11_TEXTURE2D_DESC id{};id.Width=irrSize;id.Height=irrSize;id.MipLevels=1;id.ArraySize=6;
    id.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;id.SampleDesc.Count=1;id.Usage=D3D11_USAGE_DEFAULT;
    id.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;id.MiscFlags=D3D11_RESOURCE_MISC_TEXTURECUBE;
    if(FAILED(device_->CreateTexture2D(&id,nullptr,&irradianceTex_)))return;
    D3D11_SHADER_RESOURCE_VIEW_DESC isrv{};isrv.Format=id.Format;isrv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURECUBE;isrv.TextureCube.MipLevels=1;
    if(FAILED(device_->CreateShaderResourceView(irradianceTex_.Get(),&isrv,&irradianceSrv_))){irradianceTex_.Reset();return;}

    D3D11_TEXTURE2D_DESC pd=id;pd.Width=prefSize;pd.Height=prefSize;pd.MipLevels=kPrefMips;
    if(FAILED(device_->CreateTexture2D(&pd,nullptr,&prefilterTex_))){irradianceSrv_.Reset();irradianceTex_.Reset();return;}
    D3D11_SHADER_RESOURCE_VIEW_DESC psrv{};psrv.Format=pd.Format;psrv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURECUBE;psrv.TextureCube.MipLevels=kPrefMips;
    if(FAILED(device_->CreateShaderResourceView(prefilterTex_.Get(),&psrv,&prefilterSrv_))){
        irradianceSrv_.Reset();irradianceTex_.Reset();prefilterTex_.Reset();return;
    }

    ctx_->OMSetDepthStencilState(nullptr,0);
    ctx_->OMSetBlendState(nullptr,nullptr,0xffffffff);
    ctx_->RSSetState(raster_.Get());
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(imageVS_.Get(),nullptr,0);
    ctx_->PSSetShaderResources(0,1,envSRV_.GetAddressOf());
    ctx_->PSSetSamplers(0,1,environmentSampler_.GetAddressOf());
    ctx_->PSSetConstantBuffers(0,1,iblCB_.GetAddressOf());

    auto renderFace=[&](ID3D11Texture2D* cube,UINT face,UINT mip,UINT edge,ID3D11PixelShader* ps,float roughness){
        D3D11_RENDER_TARGET_VIEW_DESC rtvd{};rtvd.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        rtvd.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        rtvd.Texture2DArray.MipSlice=mip;rtvd.Texture2DArray.FirstArraySlice=face;rtvd.Texture2DArray.ArraySize=1;
        ComPtr<ID3D11RenderTargetView> faceRtv;
        if(FAILED(device_->CreateRenderTargetView(cube,&rtvd,&faceRtv)))return;
        D3D11_VIEWPORT vp{};vp.Width=(float)edge;vp.Height=(float)edge;vp.MinDepth=0;vp.MaxDepth=1;
        ctx_->RSSetViewports(1,&vp);
        ctx_->OMSetRenderTargets(1,faceRtv.GetAddressOf(),nullptr);
        ctx_->PSSetShader(ps,nullptr,0);
        IblCB cb{};cb.iblParams={(float)face,roughness,(float)std::max(1,envWidth_),(float)std::max(1,envHeight_)};
        D3D11_MAPPED_SUBRESOURCE map{};
        if(SUCCEEDED(ctx_->Map(iblCB_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))){std::memcpy(map.pData,&cb,sizeof(cb));ctx_->Unmap(iblCB_.Get(),0);}
        ctx_->Draw(3,0);
    };

    for(UINT face=0;face<6;++face){
        renderFace(irradianceTex_.Get(),face,0,irrSize,iblIrradiancePS_.Get(),0.0f);
    }
    for(UINT mip=0;mip<kPrefMips;++mip){
        const UINT edge=std::max(1u,prefSize>>mip);
        const float roughness=(float)mip/(float)(kPrefMips-1u);
        for(UINT face=0;face<6;++face){
            renderFace(prefilterTex_.Get(),face,mip,edge,iblPrefilterPS_.Get(),roughness);
        }
    }
    ID3D11ShaderResourceView* nullSrv=nullptr;
    ctx_->PSSetShaderResources(0,1,&nullSrv);
    ctx_->OMSetRenderTargets(0,nullptr,nullptr);
}

bool D3D11PreviewRenderer::CreateTargets(unsigned w,unsigned h){
    rtv_.Reset();hdrColorRtv_.Reset();hdrColorSrv_.Reset();hdrColor_.Reset();
    hdrResolvedSrv_.Reset();hdrResolved_.Reset();
    dsv_.Reset();depthSrv_.Reset();depth_.Reset();
    depthResolveRtv_.Reset();depthResolveTex_.Reset();pickDepth_.Reset();
    if(!swap_)return false;
    ComPtr<ID3D11Texture2D> back;if(FAILED(swap_->GetBuffer(0,IID_PPV_ARGS(&back))))return false;
    if(FAILED(device_->CreateRenderTargetView(back.Get(),nullptr,&rtv_)))return false;

    D3D11_TEXTURE2D_DESC cd{};cd.Width=w;cd.Height=h;cd.MipLevels=1;cd.ArraySize=1;
    cd.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;cd.SampleDesc.Count=msaaSamples_;cd.Usage=D3D11_USAGE_DEFAULT;
    cd.BindFlags=D3D11_BIND_RENDER_TARGET|(msaaSamples_==1u?D3D11_BIND_SHADER_RESOURCE:0u);
    if(FAILED(device_->CreateTexture2D(&cd,nullptr,&hdrColor_)))return false;
    if(FAILED(device_->CreateRenderTargetView(hdrColor_.Get(),nullptr,&hdrColorRtv_)))return false;
    if(msaaSamples_==1u){
        if(FAILED(device_->CreateShaderResourceView(hdrColor_.Get(),nullptr,&hdrColorSrv_)))return false;
    }else{
        D3D11_TEXTURE2D_DESC rd=cd;rd.SampleDesc.Count=1;rd.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(device_->CreateTexture2D(&rd,nullptr,&hdrResolved_)))return false;
        if(FAILED(device_->CreateShaderResourceView(hdrResolved_.Get(),nullptr,&hdrResolvedSrv_)))return false;
    }

    D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=1;td.ArraySize=1;
    td.Format=DXGI_FORMAT_R32_TYPELESS;td.SampleDesc.Count=msaaSamples_;
    td.BindFlags=D3D11_BIND_DEPTH_STENCIL|(msaaSamples_>1u?D3D11_BIND_SHADER_RESOURCE:0u);
    if(FAILED(device_->CreateTexture2D(&td,nullptr,&depth_)))return false;
    D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{};dsvd.Format=DXGI_FORMAT_D32_FLOAT;
    dsvd.ViewDimension=msaaSamples_>1u?D3D11_DSV_DIMENSION_TEXTURE2DMS:D3D11_DSV_DIMENSION_TEXTURE2D;
    dsvd.Texture2D.MipSlice=0;
    if(FAILED(device_->CreateDepthStencilView(depth_.Get(),&dsvd,&dsv_)))return false;
    if(msaaSamples_>1u){
        D3D11_SHADER_RESOURCE_VIEW_DESC dsrv{};dsrv.Format=DXGI_FORMAT_R32_FLOAT;dsrv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DMS;
        if(FAILED(device_->CreateShaderResourceView(depth_.Get(),&dsrv,&depthSrv_)))return false;
        D3D11_TEXTURE2D_DESC drd{};drd.Width=w;drd.Height=h;drd.MipLevels=1;drd.ArraySize=1;
        drd.Format=DXGI_FORMAT_R32_FLOAT;drd.SampleDesc.Count=1;drd.BindFlags=D3D11_BIND_RENDER_TARGET;
        if(FAILED(device_->CreateTexture2D(&drd,nullptr,&depthResolveTex_)))return false;
        if(FAILED(device_->CreateRenderTargetView(depthResolveTex_.Get(),nullptr,&depthResolveRtv_)))return false;
    }
    D3D11_TEXTURE2D_DESC pd{};pd.Width=w;pd.Height=h;pd.MipLevels=1;pd.ArraySize=1;
    pd.Format=msaaSamples_>1u?DXGI_FORMAT_R32_FLOAT:DXGI_FORMAT_R32_TYPELESS;
    pd.SampleDesc.Count=1;pd.BindFlags=0;pd.Usage=D3D11_USAGE_STAGING;pd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    if(FAILED(device_->CreateTexture2D(&pd,nullptr,&pickDepth_)))return false;
    return true;
}

void D3D11PreviewRenderer::Resize(unsigned w,unsigned h){w=std::max(1u,w);h=std::max(1u,h);if(w==width_&&h==height_&&rtv_)return;width_=w;height_=h;ClampImagePan();if(!swap_)return;ctx_->OMSetRenderTargets(0,nullptr,nullptr);rtv_.Reset();hdrColorRtv_.Reset();hdrColorSrv_.Reset();hdrColor_.Reset();hdrResolvedSrv_.Reset();hdrResolved_.Reset();dsv_.Reset();depthSrv_.Reset();depth_.Reset();depthResolveRtv_.Reset();depthResolveTex_.Reset();pickDepth_.Reset();if(SUCCEEDED(swap_->ResizeBuffers(0,w,h,DXGI_FORMAT_UNKNOWN,0)))CreateTargets(w,h);}


#pragma pack(push,1)
struct DdsPixelFormat { uint32_t size,flags,fourCC,rgbBitCount,rMask,gMask,bMask,aMask; };
struct DdsHeader { uint32_t size,flags,height,width,pitchOrLinearSize,depth,mipMapCount,reserved1[11];DdsPixelFormat pf;uint32_t caps,caps2,caps3,caps4,reserved2; };
struct DdsHeaderDx10 { uint32_t dxgiFormat,resourceDimension,miscFlag,arraySize,miscFlags2; };
#pragma pack(pop)
static_assert(sizeof(DdsHeader)==124 && sizeof(DdsPixelFormat)==32 && sizeof(DdsHeaderDx10)==20);
static constexpr uint32_t FCC(char a,char b,char c,char d){return (uint32_t)(uint8_t)a|((uint32_t)(uint8_t)b<<8)|((uint32_t)(uint8_t)c<<16)|((uint32_t)(uint8_t)d<<24);}

static DXGI_FORMAT NormalizeDdsFormat(DXGI_FORMAT f,bool srgb){
    if(srgb){switch(f){case DXGI_FORMAT_R8G8B8A8_TYPELESS:case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;case DXGI_FORMAT_B8G8R8A8_TYPELESS:case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;case DXGI_FORMAT_B8G8R8X8_TYPELESS:case DXGI_FORMAT_B8G8R8X8_UNORM:case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:return DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;case DXGI_FORMAT_BC1_TYPELESS:case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC1_UNORM_SRGB:return DXGI_FORMAT_BC1_UNORM_SRGB;case DXGI_FORMAT_BC2_TYPELESS:case DXGI_FORMAT_BC2_UNORM:case DXGI_FORMAT_BC2_UNORM_SRGB:return DXGI_FORMAT_BC2_UNORM_SRGB;case DXGI_FORMAT_BC3_TYPELESS:case DXGI_FORMAT_BC3_UNORM:case DXGI_FORMAT_BC3_UNORM_SRGB:return DXGI_FORMAT_BC3_UNORM_SRGB;case DXGI_FORMAT_BC7_TYPELESS:case DXGI_FORMAT_BC7_UNORM:case DXGI_FORMAT_BC7_UNORM_SRGB:return DXGI_FORMAT_BC7_UNORM_SRGB;default:break;}}
    switch(f){case DXGI_FORMAT_R8G8B8A8_TYPELESS:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:return DXGI_FORMAT_R8G8B8A8_UNORM;case DXGI_FORMAT_B8G8R8A8_TYPELESS:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:return DXGI_FORMAT_B8G8R8A8_UNORM;case DXGI_FORMAT_B8G8R8X8_TYPELESS:case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:return DXGI_FORMAT_B8G8R8X8_UNORM;case DXGI_FORMAT_BC1_TYPELESS:case DXGI_FORMAT_BC1_UNORM_SRGB:return DXGI_FORMAT_BC1_UNORM;case DXGI_FORMAT_BC2_TYPELESS:case DXGI_FORMAT_BC2_UNORM_SRGB:return DXGI_FORMAT_BC2_UNORM;case DXGI_FORMAT_BC3_TYPELESS:case DXGI_FORMAT_BC3_UNORM_SRGB:return DXGI_FORMAT_BC3_UNORM;case DXGI_FORMAT_BC4_TYPELESS:return DXGI_FORMAT_BC4_UNORM;case DXGI_FORMAT_BC5_TYPELESS:return DXGI_FORMAT_BC5_UNORM;case DXGI_FORMAT_BC6H_TYPELESS:return DXGI_FORMAT_BC6H_UF16;case DXGI_FORMAT_BC7_TYPELESS:case DXGI_FORMAT_BC7_UNORM_SRGB:return DXGI_FORMAT_BC7_UNORM;default:return f;}
}
static bool DdsSurfaceInfo(DXGI_FORMAT f,uint32_t w,uint32_t h,size_t&row,size_t&slice){
    size_t block=0;switch(f){case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC1_UNORM_SRGB:case DXGI_FORMAT_BC4_UNORM:case DXGI_FORMAT_BC4_SNORM:block=8;break;case DXGI_FORMAT_BC2_UNORM:case DXGI_FORMAT_BC2_UNORM_SRGB:case DXGI_FORMAT_BC3_UNORM:case DXGI_FORMAT_BC3_UNORM_SRGB:case DXGI_FORMAT_BC5_UNORM:case DXGI_FORMAT_BC5_SNORM:case DXGI_FORMAT_BC6H_UF16:case DXGI_FORMAT_BC6H_SF16:case DXGI_FORMAT_BC7_UNORM:case DXGI_FORMAT_BC7_UNORM_SRGB:block=16;break;default:break;}
    if(block){row=((size_t)w+3u)/4u*block;slice=row*(((size_t)h+3u)/4u);return true;}
    size_t bpp=0;switch(f){case DXGI_FORMAT_R8_UNORM:bpp=1;break;case DXGI_FORMAT_R8G8_UNORM:case DXGI_FORMAT_R16_FLOAT:bpp=2;break;case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:case DXGI_FORMAT_B8G8R8X8_UNORM:case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:case DXGI_FORMAT_R32_FLOAT:bpp=4;break;case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R32G32_FLOAT:bpp=8;break;case DXGI_FORMAT_R32G32B32A32_FLOAT:bpp=16;break;default:return false;}row=(size_t)w*bpp;slice=row*(size_t)h;return true;
}
static DXGI_FORMAT LegacyDdsFormat(const DdsPixelFormat&pf){
    constexpr uint32_t DDPF_FOURCC=0x4,DDPF_RGB=0x40;
    if(pf.flags&DDPF_FOURCC){switch(pf.fourCC){case FCC('D','X','T','1'):return DXGI_FORMAT_BC1_UNORM;case FCC('D','X','T','3'):return DXGI_FORMAT_BC2_UNORM;case FCC('D','X','T','5'):return DXGI_FORMAT_BC3_UNORM;case FCC('A','T','I','1'):case FCC('B','C','4','U'):return DXGI_FORMAT_BC4_UNORM;case FCC('B','C','4','S'):return DXGI_FORMAT_BC4_SNORM;case FCC('A','T','I','2'):case FCC('B','C','5','U'):return DXGI_FORMAT_BC5_UNORM;case FCC('B','C','5','S'):return DXGI_FORMAT_BC5_SNORM;case 111:return DXGI_FORMAT_R16_FLOAT;case 112:return DXGI_FORMAT_R16G16_FLOAT;case 113:return DXGI_FORMAT_R16G16B16A16_FLOAT;case 114:return DXGI_FORMAT_R32_FLOAT;case 115:return DXGI_FORMAT_R32G32_FLOAT;case 116:return DXGI_FORMAT_R32G32B32A32_FLOAT;default:return DXGI_FORMAT_UNKNOWN;}}
    if((pf.flags&DDPF_RGB)&&pf.rgbBitCount==32){if(pf.rMask==0x000000ff&&pf.gMask==0x0000ff00&&pf.bMask==0x00ff0000&&pf.aMask==0xff000000)return DXGI_FORMAT_R8G8B8A8_UNORM;if(pf.rMask==0x00ff0000&&pf.gMask==0x0000ff00&&pf.bMask==0x000000ff&&pf.aMask==0xff000000)return DXGI_FORMAT_B8G8R8A8_UNORM;if(pf.rMask==0x00ff0000&&pf.gMask==0x0000ff00&&pf.bMask==0x000000ff&&pf.aMask==0)return DXGI_FORMAT_B8G8R8X8_UNORM;}
    return DXGI_FORMAT_UNKNOWN;
}
static bool DdsPayloadIsHdr(const TextureImagePtr&image){
    if(!image||image->storage!=TextureStorage::Dds||image->encoded.size()<128||std::memcmp(image->encoded.data(),"DDS ",4)!=0)return false;DdsHeader h{};std::memcpy(&h,image->encoded.data()+4,sizeof(h));DXGI_FORMAT f=DXGI_FORMAT_UNKNOWN;if(h.pf.fourCC==FCC('D','X','1','0')){if(image->encoded.size()<4+sizeof(DdsHeader)+sizeof(DdsHeaderDx10))return false;DdsHeaderDx10 x{};std::memcpy(&x,image->encoded.data()+4+sizeof(DdsHeader),sizeof(x));f=(DXGI_FORMAT)x.dxgiFormat;}else f=LegacyDdsFormat(h.pf);switch(f){case DXGI_FORMAT_BC6H_TYPELESS:case DXGI_FORMAT_BC6H_UF16:case DXGI_FORMAT_BC6H_SF16:case DXGI_FORMAT_R16_FLOAT:case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R32_FLOAT:case DXGI_FORMAT_R32G32_FLOAT:case DXGI_FORMAT_R32G32B32A32_FLOAT:return true;default:return false;}
}

static ComPtr<ID3D11ShaderResourceView> CreateDdsSrv(ID3D11Device*device,const TextureImagePtr&image,bool srgb){
    ComPtr<ID3D11ShaderResourceView>srv;if(!device||!image||image->storage!=TextureStorage::Dds||image->encoded.size()<128)return srv;const uint8_t*data=image->encoded.data();if(std::memcmp(data,"DDS ",4)!=0)return srv;DdsHeader h{};std::memcpy(&h,data+4,sizeof(h));if(h.size!=124||h.pf.size!=32||!h.width||!h.height||h.width>8192||h.height>8192||h.depth>1)return srv;
    size_t offset=4+sizeof(DdsHeader);DXGI_FORMAT fmt=DXGI_FORMAT_UNKNOWN;uint32_t arraySize=1;bool cube=(h.caps2&0x200u)!=0;
    if(h.pf.fourCC==FCC('D','X','1','0')){if(image->encoded.size()<offset+sizeof(DdsHeaderDx10))return srv;DdsHeaderDx10 x{};std::memcpy(&x,data+offset,sizeof(x));offset+=sizeof(x);if(x.resourceDimension!=3||x.arraySize!=1||(x.miscFlag&0x4u))return srv;fmt=(DXGI_FORMAT)x.dxgiFormat;arraySize=x.arraySize;}else fmt=LegacyDdsFormat(h.pf);if(cube||arraySize!=1||fmt==DXGI_FORMAT_UNKNOWN)return srv;fmt=NormalizeDdsFormat(fmt,srgb);
    const uint32_t mipCount=std::max(1u,h.mipMapCount);std::vector<D3D11_SUBRESOURCE_DATA>init;init.reserve(mipCount);uint32_t w=h.width,hh=h.height;for(uint32_t m=0;m<mipCount;++m){size_t row=0,slice=0;if(!DdsSurfaceInfo(fmt,w,hh,row,slice)||offset>image->encoded.size()||slice>image->encoded.size()-offset||row>UINT_MAX)return{};D3D11_SUBRESOURCE_DATA sd{};sd.pSysMem=data+offset;sd.SysMemPitch=(UINT)row;init.push_back(sd);offset+=slice;w=std::max(1u,w/2);hh=std::max(1u,hh/2);}
    D3D11_TEXTURE2D_DESC td{};td.Width=h.width;td.Height=h.height;td.MipLevels=mipCount;td.ArraySize=1;td.Format=fmt;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;ComPtr<ID3D11Texture2D>tex;if(FAILED(device->CreateTexture2D(&td,init.data(),&tex)))return{};if(FAILED(device->CreateShaderResourceView(tex.Get(),nullptr,&srv)))return{};return srv;
}

ComPtr<ID3D11ShaderResourceView> D3D11PreviewRenderer::CreateLdrTexture(const TextureImagePtr& image,bool srgb) const{
    ComPtr<ID3D11ShaderResourceView> srv;
    if(!device_||!ctx_||!image||image->empty()||image->width>4096||image->height>4096)return srv;
    if(image->storage==TextureStorage::Dds)return CreateDdsSrv(device_.Get(),image,srgb);
    const DXGI_FORMAT format=srgb?DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:DXGI_FORMAT_R8G8B8A8_UNORM;
    UINT support=0;const bool autogen=SUCCEEDED(device_->CheckFormatSupport(format,&support))&&
        (support&D3D11_FORMAT_SUPPORT_MIP_AUTOGEN)!=0;
    D3D11_TEXTURE2D_DESC td{};td.Width=(UINT)image->width;td.Height=(UINT)image->height;
    td.MipLevels=autogen?0u:1u;td.ArraySize=1;td.Format=format;td.SampleDesc.Count=1;
    td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|(autogen?D3D11_BIND_RENDER_TARGET:0u);
    td.MiscFlags=autogen?D3D11_RESOURCE_MISC_GENERATE_MIPS:0u;
    ComPtr<ID3D11Texture2D> tex;if(FAILED(device_->CreateTexture2D(&td,nullptr,&tex)))return srv;
    ctx_->UpdateSubresource(tex.Get(),0,nullptr,image->rgba8.data(),(UINT)image->width*4u,0);
    if(FAILED(device_->CreateShaderResourceView(tex.Get(),nullptr,&srv)))return {};
    if(autogen)ctx_->GenerateMips(srv.Get());
    return srv;
}

static bool HdrUploadDiagnosticEnabled() noexcept {
    const wchar_t* value = _wgetenv(L"QIEWER_EXR_GPU_UPLOAD_VERIFY");
    return value && *value && wcscmp(value, L"0") != 0;
}

static bool VerifyHdrUploadRoundTrip(ID3D11Device* device, ID3D11DeviceContext* context,
    ID3D11Texture2D* texture, const HdrImageData& image, std::wstring& error) {
    if (!device || !context || !texture || image.empty()) return false;
    D3D11_TEXTURE2D_DESC source{};
    texture->GetDesc(&source);
    if (source.Width != static_cast<UINT>(image.width) || source.Height != static_cast<UINT>(image.height) ||
        source.Format != DXGI_FORMAT_R16G16B16A16_FLOAT) {
        error=L"EXR GPU 验证失败：纹理尺寸/格式与 CPU reference 不一致。"; return false;
    }
    D3D11_TEXTURE2D_DESC staging=source;
    staging.MipLevels=1; staging.ArraySize=1; staging.BindFlags=0; staging.MiscFlags=0;
    staging.Usage=D3D11_USAGE_STAGING; staging.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> readback;
    if (FAILED(device->CreateTexture2D(&staging,nullptr,&readback))) {
        error=L"EXR GPU 验证失败：无法创建 readback 纹理。"; return false;
    }
    context->CopySubresourceRegion(readback.Get(),0,0,0,0,texture,0,nullptr);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped))) {
        error=L"EXR GPU 验证失败：无法 Map readback 纹理。"; return false;
    }
    const size_t rowBytes=static_cast<size_t>(image.width)*4u*sizeof(uint16_t);
    bool same=mapped.RowPitch>=rowBytes;
    for (int y=0; same && y<image.height; ++y) {
        const auto* gpu=static_cast<const uint8_t*>(mapped.pData)+static_cast<size_t>(y)*mapped.RowPitch;
        const auto* cpu=reinterpret_cast<const uint8_t*>(image.rgba16.data()+static_cast<size_t>(y)*image.width*4u);
        same=std::memcmp(gpu,cpu,rowBytes)==0;
    }
    context->Unmap(readback.Get(),0);
    if (!same) { error=L"EXR GPU 验证失败：RGBA16F 上传后像素/row pitch 与 CPU reference 不一致。"; return false; }
    return true;
}

bool D3D11PreviewRenderer::CreateHdrTexture(const HdrImageData& image,bool buildMips,ComPtr<ID3D11Texture2D>& tex,ComPtr<ID3D11ShaderResourceView>& srv,std::wstring& error) const{
    if(image.empty()){error=L"HDRI 数据为空。";return false;}
    if(!device_||!ctx_){error=L"D3D11 设备未初始化。";return false;}
    const uint64_t pixels=static_cast<uint64_t>(image.width)*static_cast<uint64_t>(image.height);
    if(image.width>8192||image.height>8192||pixels>32ull*1024ull*1024ull){error=L"HDRI 超过预览安全预算。";return false;}
    const uint64_t expectedValues=pixels*4ull;
    const uint64_t basePitch=static_cast<uint64_t>(image.width)*4ull*sizeof(uint16_t);
    if(expectedValues!=image.rgba16.size()||basePitch>UINT_MAX){error=L"HDRI CPU buffer 尺寸或 row pitch 异常。";return false;}
    UINT support=0;const bool autogen=buildMips&&SUCCEEDED(device_->CheckFormatSupport(DXGI_FORMAT_R16G16B16A16_FLOAT,&support))&&
        (support&D3D11_FORMAT_SUPPORT_MIP_AUTOGEN)!=0;
    D3D11_TEXTURE2D_DESC td{};td.Width=(UINT)image.width;td.Height=(UINT)image.height;td.MipLevels=autogen?0u:1u;
    td.ArraySize=1;td.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_DEFAULT;
    td.BindFlags=D3D11_BIND_SHADER_RESOURCE|(autogen?D3D11_BIND_RENDER_TARGET:0u);td.MiscFlags=autogen?D3D11_RESOURCE_MISC_GENERATE_MIPS:0u;
    tex.Reset();srv.Reset();
    if(FAILED(device_->CreateTexture2D(&td,nullptr,&tex))){error=L"创建 RGBA16F HDRI GPU 纹理失败，可能显存不足。";return false;}
    ctx_->UpdateSubresource(tex.Get(),0,nullptr,image.rgba16.data(),static_cast<UINT>(basePitch),0);
    if(FAILED(device_->CreateShaderResourceView(tex.Get(),nullptr,&srv))){error=L"创建 HDRI SRV 失败。";tex.Reset();return false;}
    if(autogen)ctx_->GenerateMips(srv.Get());
    if(HdrUploadDiagnosticEnabled()&&!VerifyHdrUploadRoundTrip(device_.Get(),ctx_.Get(),tex.Get(),image,error)){srv.Reset();tex.Reset();return false;}
    return true;
}

bool D3D11PreviewRenderer::CreateImmutableMeshBuffers(
    const std::vector<Vertex>& vertices,
    const std::vector<uint32_t>& indices,
    const std::vector<uint32_t>* wireEdges,
    ComPtr<ID3D11Buffer>& vb,
    ComPtr<ID3D11Buffer>& ib,
    ComPtr<ID3D11Buffer>& wireEdgeIb,
    uint32_t& wireEdgeIndexCount,
    std::wstring& error) const {
    vb.Reset();
    ib.Reset();
    wireEdgeIb.Reset();
    wireEdgeIndexCount = 0u;
    if (vertices.empty() || indices.empty()) { error = L"模型为空。"; return false; }
    const uint64_t vbBytes = static_cast<uint64_t>(vertices.size()) * sizeof(Vertex);
    const uint64_t ibBytes = static_cast<uint64_t>(indices.size()) * sizeof(uint32_t);
    if (vbBytes > std::numeric_limits<UINT>::max() || ibBytes > std::numeric_limits<UINT>::max()) {
        error = L"模型缓冲超过 D3D11 单资源 4GB 上限。";
        return false;
    }
    D3D11_BUFFER_DESC bd{};
    D3D11_SUBRESOURCE_DATA init{};
    bd.ByteWidth = static_cast<UINT>(vbBytes);
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    init.pSysMem = vertices.data();
    if (FAILED(device_->CreateBuffer(&bd, &init, &vb))) { error = L"创建顶点缓冲失败。"; return false; }
    bd.ByteWidth = static_cast<UINT>(ibBytes);
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    init.pSysMem = indices.data();
    if (FAILED(device_->CreateBuffer(&bd, &init, &ib))) { error = L"创建索引缓冲失败。"; vb.Reset(); return false; }
    if (wireEdges && !wireEdges->empty()) {
        const uint64_t edgeBytes = static_cast<uint64_t>(wireEdges->size()) * sizeof(uint32_t);
        if (edgeBytes <= std::numeric_limits<UINT>::max()) {
            D3D11_BUFFER_DESC ebd{};
            ebd.ByteWidth = static_cast<UINT>(edgeBytes);
            ebd.Usage = D3D11_USAGE_IMMUTABLE;
            ebd.BindFlags = D3D11_BIND_INDEX_BUFFER;
            D3D11_SUBRESOURCE_DATA einit{};
            einit.pSysMem = wireEdges->data();
            if (SUCCEEDED(device_->CreateBuffer(&ebd, &einit, &wireEdgeIb))) {
                wireEdgeIndexCount = static_cast<uint32_t>(wireEdges->size());
            }
        }
    }
    return true;
}

bool D3D11PreviewRenderer::CreateGeometryBuffers(const ModelData&m,ComPtr<ID3D11Buffer>&vb,ComPtr<ID3D11Buffer>&ib,std::wstring& error) const{
    ComPtr<ID3D11Buffer> unusedWire;
    uint32_t unusedCount = 0u;
    return CreateImmutableMeshBuffers(m.vertices, m.indices, nullptr, vb, ib, unusedWire, unusedCount, error);
}

bool D3D11PreviewRenderer::PrepareShadingGeometry(const ModelShadingGeometry& geometry,
                                                  PreparedShadingGeometry& out,
                                                  std::wstring& error) const {
    out = {};
    if (!CreateImmutableMeshBuffers(geometry.vertices, geometry.indices, &geometry.wireframeEdgeIndices,
                                    out.vb, out.ib, out.wireEdgeIb, out.wireEdgeIndexCount, error)) {
        return false;
    }
    if (!geometry.wireframeEdgeIndices.empty() && !out.wireEdgeIb) {
        out = {};
        error = L"创建线框边缓冲失败。";
        return false;
    }
    return true;
}

bool D3D11PreviewRenderer::PrepareModel(const ModelData&m,PreparedModel&out,std::wstring&error) const{
    out={};if(!CreateImmutableMeshBuffers(m.vertices,m.indices,&m.wireframeEdgeIndices,out.vb,out.ib,out.wireEdgeIb,out.wireEdgeIndexCount,error))return false;std::unordered_map<const TextureImageData*,ComPtr<ID3D11ShaderResourceView>> linear,srgb;
    auto upload=[&](const TextureImagePtr&p,bool isSrgb){if(!p)return ComPtr<ID3D11ShaderResourceView>{};auto&map=isSrgb?srgb:linear;auto it=map.find(p.get());if(it!=map.end())return it->second;auto s=CreateLdrTexture(p,isSrgb);map[p.get()]=s;return s;};
    out.materials.reserve(m.materials.size());for(const auto&mat:m.materials){PreparedMaterial g{};g.data=mat;g.baseColor=upload(mat.baseColorTexture,true);g.normal=upload(mat.normalTexture,false);g.roughness=upload(mat.roughnessTexture,false);g.metallic=upload(mat.metallicTexture,false);g.ao=upload(mat.aoTexture,false);g.height=upload(mat.heightTexture,false);g.opacity=upload(mat.opacityTexture,false);g.data.baseColorTexture.reset();g.data.normalTexture.reset();g.data.roughnessTexture.reset();g.data.metallicTexture.reset();g.data.aoTexture.reset();g.data.heightTexture.reset();g.data.opacityTexture.reset();out.materials.push_back(std::move(g));}
    out.sourceFaces = m.sourceFaces;
    if(out.materials.empty())out.materials.emplace_back();out.submeshes=m.submeshes;out.boundsMin=m.boundsMin;out.boundsMax=m.boundsMax;out.materialPreview=m.materialPreview;
    out.hasOriginalMaterial=AnalyzeModelMaterialAvailability(m).hasOriginalMaterial;
    for(const auto&sm:out.submeshes){
        if(sm.materialIndex>=out.materials.size())continue;
        const auto&material=out.materials[sm.materialIndex];
        const bool hasTexture=material.baseColor.Get()!=nullptr||material.normal.Get()!=nullptr||material.roughness.Get()!=nullptr||material.metallic.Get()!=nullptr||material.ao.Get()!=nullptr||material.height.Get()!=nullptr||material.opacity.Get()!=nullptr;
        out.hasOriginalMaterial=out.hasOriginalMaterial||hasTexture;
        out.hasOriginalTexture=out.hasOriginalTexture||hasTexture;
    }
    return true;
}

bool D3D11PreviewRenderer::PrepareHdr(const HdrImageData&img,bool buildMips,PreparedImage&out,std::wstring&error) const{out={};if(!CreateHdrTexture(img,buildMips,out.texture,out.srv,error))return false;out.width=img.width;out.height=img.height;out.equirectangular=img.explicitEquirectangular;out.suggestedEquirectangular=img.suggestedEquirectangular;out.hdrImage=true;return true;}
bool D3D11PreviewRenderer::PrepareLdrImage(const TextureImagePtr&img,PreparedImage&out,std::wstring&error) const{out={};if(!img||img->empty()){error=L"图片数据为空。";return false;}out.hdrImage=DdsPayloadIsHdr(img);out.srv=CreateLdrTexture(img,!out.hdrImage);if(!out.srv){error=L"创建 TGA/DDS GPU 纹理失败，格式可能不受当前 D3D11 路径支持。";return false;}ComPtr<ID3D11Resource>res;out.srv->GetResource(&res);if(res)res.As(&out.texture);out.width=img->width;out.height=img->height;return true;}

void D3D11PreviewRenderer::UnbindModelInputAssembler() noexcept {
    if (!ctx_) return;
    ID3D11Buffer* nullVertexBuffer = nullptr;
    UINT zero = 0u;
    ctx_->IASetVertexBuffers(0u, 1u, &nullVertexBuffer, &zero, &zero);
    ctx_->IASetIndexBuffer(nullptr, DXGI_FORMAT_R32_UINT, 0u);
}

void D3D11PreviewRenderer::ReleaseModelContent(){
    UnbindModelInputAssembler();
    vb_.Reset();ib_.Reset();wireEdgeIb_.Reset();wireEdgeIndexCount_=0u;
    originalVb_.Reset();originalIb_.Reset();originalWireEdgeIb_.Reset();originalWireEdgeIndexCount_=0u;
    modelShadingMode_=ModelShadingMode::Original;modelShadingAngleDeg_=kDefaultModelShadingAngleDeg;
    materials_.clear();submeshes_.clear();boundsMin_={};boundsMax_={};
    sourceModelFaces_ = {};
    materials_.shrink_to_fit();submeshes_.shrink_to_fit();
}
void D3D11PreviewRenderer::ReleaseImageContent(){imageSRV_.Reset();imageTexture_.Reset();imageWidth_=imageHeight_=0;image360_=false;imageSuggested360_=false;imageHdr_=true;image2DPresentationRect_={};}

void D3D11PreviewRenderer::CommitModel(PreparedModel&&m){
    modelMaterialPreset_=ModelMaterialPreset::Gray;
    preferredModelMaterialPreset_=ModelMaterialPreset::Gray;
    modelMaterialPresetCustomized_=false;
    ClearEnvironment();
    CommitModelPreservingViewAndEnvironment(std::move(m));
    environmentEnabled_ = true;
    ResetView();
}
void D3D11PreviewRenderer::CommitModelPreservingViewAndEnvironment(PreparedModel&&m){
    ReleaseModelContent();ReleaseImageContent();
    vb_=std::move(m.vb);ib_=std::move(m.ib);wireEdgeIb_=std::move(m.wireEdgeIb);wireEdgeIndexCount_=m.wireEdgeIndexCount;
    originalVb_=vb_;originalIb_=ib_;originalWireEdgeIb_=wireEdgeIb_;originalWireEdgeIndexCount_=wireEdgeIndexCount_;
    modelShadingMode_=ModelShadingMode::Original;modelShadingAngleDeg_=kDefaultModelShadingAngleDeg;
    submeshes_=std::move(m.submeshes);materials_=std::move(m.materials);boundsMin_=m.boundsMin;boundsMax_=m.boundsMax;materialPreview_=m.materialPreview;hasOriginalModelMaterial_=m.hasOriginalMaterial;hasOriginalModelTexture_=m.hasOriginalTexture;if(!modelMaterialPresetCustomized_)preferredModelMaterialPreset_=DefaultModelMaterialPreset(hasOriginalModelTexture_);modelMaterialPreset_=EffectiveModelMaterialPreset(preferredModelMaterialPreset_,hasOriginalModelMaterial_);sourceModelFaces_=m.sourceFaces;mode_=Mode::Model;
}
void D3D11PreviewRenderer::CommitShadingGeometry(PreparedShadingGeometry&& geometry,
                                                 ModelShadingMode mode,
                                                 std::uint16_t angleDeg) noexcept {
    if (mode_ != Mode::Model || materialPreview_ || geometry.empty()) return;
    UnbindModelInputAssembler();
    vb_ = std::move(geometry.vb);
    ib_ = std::move(geometry.ib);
    wireEdgeIb_ = std::move(geometry.wireEdgeIb);
    wireEdgeIndexCount_ = geometry.wireEdgeIndexCount;
    modelShadingMode_ = mode;
    if (mode == ModelShadingMode::Angle) {
        modelShadingAngleDeg_ = angleDeg;
    }
}
bool D3D11PreviewRenderer::RestoreOriginalShadingGeometry() noexcept {
    if (mode_ != Mode::Model || materialPreview_ || !originalVb_ || !originalIb_) return false;
    UnbindModelInputAssembler();
    vb_ = originalVb_;
    ib_ = originalIb_;
    wireEdgeIb_ = originalWireEdgeIb_;
    wireEdgeIndexCount_ = originalWireEdgeIndexCount_;
    modelShadingMode_ = ModelShadingMode::Original;
    return true;
}
void D3D11PreviewRenderer::CommitImage(PreparedImage&&img){ClearEnvironment();ReleaseModelContent();ReleaseImageContent();materialPreview_=false;hasOriginalModelMaterial_=false;hasOriginalModelTexture_=false;modelMaterialPreset_=ModelMaterialPreset::Gray;preferredModelMaterialPreset_=ModelMaterialPreset::Gray;modelMaterialPresetCustomized_=false;imageTexture_=std::move(img.texture);imageSRV_=std::move(img.srv);imageWidth_=img.width;imageHeight_=img.height;imageSuggested360_=img.equirectangular||img.suggestedEquirectangular;image360_=false;imageHdr_=img.hdrImage;mode_=Mode::Image;environmentEnabled_=true;ResetView();}
D3D11PreviewRenderer::FlatImagePresentation D3D11PreviewRenderer::CaptureFlatImage() const {
    if (mode_ != Mode::Image || image360_ || !imageSRV_) return {};
    return {{imageTexture_, imageSRV_, imageWidth_, imageHeight_, false, imageSuggested360_, imageHdr_},
            imageZoom_, imagePanX_, imagePanY_};
}

void D3D11PreviewRenderer::RestoreFlatImage(FlatImagePresentation&& presentation) {
    CommitImage(std::move(presentation.image));
    imageZoom_ = presentation.zoom;
    imagePanX_ = presentation.panX;
    imagePanY_ = presentation.panY;
    ClampImagePan();
}
void D3D11PreviewRenderer::CommitEnvironment(PreparedImage&&img){ClearEnvironment();if(!img.equirectangular&&!img.suggestedEquirectangular)return;envTexture_=std::move(img.texture);envSRV_=std::move(img.srv);envWidth_=img.width;envHeight_=img.height;BakeEnvironmentIbl();}
void D3D11PreviewRenderer::ApplyPbrPreviewState(const pbr::PreviewState& state) noexcept {
    pbrPreviewState_=state;
    if(materialPreview_){
        lightYaw_=XMConvertToRadians(state.lightRotationDeg);
    }
}

bool D3D11PreviewRenderer::SetGeometry(const ModelData&m,std::wstring&error){ComPtr<ID3D11Buffer> vb,ib;if(!CreateGeometryBuffers(m,vb,ib,error))return false;ReleaseImageContent();vb_=std::move(vb);ib_=std::move(ib);submeshes_=m.submeshes;boundsMin_=m.boundsMin;boundsMax_=m.boundsMax;mode_=Mode::Model;FitModel();return true;}
void D3D11PreviewRenderer::ClearEnvironment(){irradianceSrv_.Reset();irradianceTex_.Reset();prefilterSrv_.Reset();prefilterTex_.Reset();envSRV_.Reset();envTexture_.Reset();envWidth_=envHeight_=0;}
void D3D11PreviewRenderer::RetireGpuPipeline() noexcept {
    if (!ctx_) return;
    ctx_->ClearState();
    if (device_) {
        D3D11_QUERY_DESC qd{};
        qd.Query = D3D11_QUERY_EVENT;
        ComPtr<ID3D11Query> query;
        if (!hostSurface_) {
            static thread_local ID3D11Device* workerQueryDevice = nullptr;
            static thread_local ComPtr<ID3D11Query> workerQuery;
            if (workerQueryDevice != device_.Get()) {
                workerQuery.Reset();
                workerQueryDevice = device_.Get();
            }
            if (!workerQuery) {
                device_->CreateQuery(&qd, &workerQuery);
            }
            query = workerQuery;
        } else {
            device_->CreateQuery(&qd, &query);
        }
        if (query) {
            ctx_->End(query.Get());
            ctx_->Flush();
            while (ctx_->GetData(query.Get(), nullptr, 0u, 0u) == S_FALSE) {
                YieldProcessor();
            }
            return;
        }
    }
    ctx_->Flush();
}

void D3D11PreviewRenderer::ClearContent(){
    RetireGpuPipeline();
    ClearEnvironment();
    ReleaseModelContent();
    ReleaseImageContent();
    RetireGpuPipeline();
    mode_=Mode::Empty;
    wireframe_=false;
    environmentEnabled_=true;
    materialPreview_=false;
    modelMaterialPreset_=ModelMaterialPreset::Gray;
    preferredModelMaterialPreset_=ModelMaterialPreset::Gray;
    modelMaterialPresetCustomized_=false;
    hasOriginalModelMaterial_=false;
    hasOriginalModelTexture_=false;
}

bool D3D11PreviewRenderer::SetModelMaterialPreview(ModelMaterialPreset preset) noexcept {
    if (mode_ != Mode::Model || materialPreview_ || !IsValidModelMaterialPreset(preset) ||
        (preset == ModelMaterialPreset::Original && !hasOriginalModelMaterial_)) {
        return false;
    }
    preferredModelMaterialPreset_ = preset;
    modelMaterialPreset_ = preset;
    modelMaterialPresetCustomized_ = true;
    return true;
}

ID3D11SamplerState* D3D11PreviewRenderer::MaterialSampler(const TextureSamplingData&s) const{const size_t f=(size_t)s.filter,u=(size_t)s.wrapU,v=(size_t)s.wrapV;const size_t ix=std::min<size_t>(17,f*9+u*3+v);return materialSamplers_[ix].Get();}

void D3D11PreviewRenderer::FitModel(){if(mode_!=Mode::Model)return;target_={(boundsMin_.x+boundsMax_.x)*0.5f,(boundsMin_.y+boundsMax_.y)*0.5f,(boundsMin_.z+boundsMax_.z)*0.5f};float dx=boundsMax_.x-boundsMin_.x,dy=boundsMax_.y-boundsMin_.y,dz=boundsMax_.z-boundsMin_.z;modelRadius_=std::max(0.001f,0.5f*std::sqrt(dx*dx+dy*dy+dz*dz));distance_=modelRadius_*2.8f*sinf(XM_PIDIV4*0.5f)/sinf(ModelVerticalFov()*0.5f);}
void D3D11PreviewRenderer::ResetView(){if(mode_==Mode::Model){yaw_=materialPreview_?0.65f:0.0f;pitch_=materialPreview_?0.35f:0.0f;roll_=0.0f;modelFocalLengthMm_=kDefaultModelFocalLengthMm;FitModel();lightYaw_=materialPreview_?-2.1815f:0.0f;lightPitch_=materialPreview_?-1.0228175f:0.0f;}else if(mode_==Mode::Image){imageYaw_=0;imagePitch_=0;imageRoll_=0.0f;imageFov_=90.0f;imageZoom_=1.0f;imagePanX_=imagePanY_=0.0f;}}
void D3D11PreviewRenderer::Orbit(float dx,float dy){if(mode_==Mode::Model){yaw_+=dx*0.0056f;pitch_=std::clamp(pitch_-dy*0.0056f,-1.50f,1.50f);}else if(mode_==Mode::Image&&image360_){imageYaw_+=dx*0.0035f;imagePitch_=std::clamp(imagePitch_+dy*0.0035f,-1.50f,1.50f);}}
void D3D11PreviewRenderer::Roll(float dx){if(!std::isfinite(dx))return;if(mode_==Mode::Model){roll_=std::remainder(roll_-dx*0.0056f,XM_2PI);}else if(mode_==Mode::Image&&image360_){imageRoll_=std::remainder(imageRoll_-dx*0.008f,XM_2PI);}}
void D3D11PreviewRenderer::ResetRoll() noexcept{if(mode_==Mode::Model)roll_=0.0f;else if(mode_==Mode::Image)imageRoll_=0.0f;}
void D3D11PreviewRenderer::OrbitLight(float dx,float dy){if(mode_!=Mode::Model)return;lightYaw_+=dx*0.008f;lightPitch_=std::clamp(lightPitch_+dy*0.008f,-1.50f,1.50f);}
float D3D11PreviewRenderer::ImageActualZoom() const noexcept {
    if(mode_!=Mode::Image||image360_||imageWidth_<=0||imageHeight_<=0||width_==0||height_==0)return 1.0f;
    const float fit=std::min((float)width_/(float)imageWidth_,(float)height_/(float)imageHeight_);
    return std::clamp(1.0f/std::max(fit,1.0e-6f),0.10f,32.0f);
}
void D3D11PreviewRenderer::ClampImagePan() noexcept {
    if(mode_!=Mode::Image||image360_||imageWidth_<=0||imageHeight_<=0){if(mode_==Mode::Image&&!image360_){imagePanX_=0.0f;imagePanY_=0.0f;}return;}
    const float screenAspect=(float)std::max(1u,width_)/(float)std::max(1u,height_);
    const float imageAspect=(float)imageWidth_/(float)imageHeight_;
    const float sx=screenAspect>imageAspect?screenAspect/imageAspect:1.0f;
    const float sy=screenAspect>imageAspect?1.0f:imageAspect/screenAspect;
    const float zoom=std::max(0.10f,imageZoom_);
    const float maxX=std::max(0.0f,1.0f-sx/zoom);
    const float maxY=std::max(0.0f,1.0f-sy/zoom);
    imagePanX_=std::clamp(imagePanX_,-maxX,maxX);
    imagePanY_=std::clamp(imagePanY_,-maxY,maxY);
}
void D3D11PreviewRenderer::Pan(float dx,float dy){if(mode_==Mode::Model){const float scale=2.0f*distance_*tanf(ModelVerticalFov()*0.5f)/static_cast<float>(height_);XMVECTOR forward=XMVectorSet(cosf(pitch_)*sinf(yaw_),sinf(pitch_),cosf(pitch_)*cosf(yaw_),0);XMVECTOR right=XMVector3Normalize(XMVector3Cross(XMVectorSet(0,1,0,0),forward));XMVECTOR up=XMVector3Normalize(XMVector3Cross(forward,right));XMVECTOR t=XMLoadFloat3(&target_)+right*(-dx*scale)+up*(dy*scale);XMStoreFloat3(&target_,t);return;}if(mode_==Mode::Image&&!image360_){const float screenAspect=(float)std::max(1u,width_)/(float)std::max(1u,height_);const float imageAspect=imageHeight_>0?(float)imageWidth_/(float)imageHeight_:1.0f;const float sx=screenAspect>imageAspect?screenAspect/imageAspect:1.0f;const float sy=screenAspect>imageAspect?1.0f:imageAspect/screenAspect;const float zoom=std::max(0.10f,imageZoom_);imagePanX_-=2.0f*dx*sx/(std::max(1.0f,(float)width_)*zoom);imagePanY_-=2.0f*dy*sy/(std::max(1.0f,(float)height_)*zoom);ClampImagePan();}}
void D3D11PreviewRenderer::Zoom(float d){if(mode_==Mode::Model){
    const float zoomRadius = modelRadius_ * (modelFocalLengthMm_ / kDefaultModelFocalLengthMm);
    distance_=std::clamp(distance_*powf(0.88f,d/120.0f),zoomRadius*0.03f,zoomRadius*100.0f);
}else if(mode_==Mode::Image&&image360_)imageFov_=std::clamp(imageFov_-(d/120.0f)*5.0f,20.0f,120.0f);else if(mode_==Mode::Image){imageZoom_=std::clamp(imageZoom_*powf(1.15f,d/120.0f),0.10f,32.0f);ClampImagePan();}}
void D3D11PreviewRenderer::AdjustFocalLength(float wheelDelta) {
    if (mode_ != Mode::Model) return;
    // Perspective scale at the orbit target is proportional to focal length
    // divided by distance. Move the eye by the same ratio while keeping the
    // target fixed so only points at other depths change their relative scale.
    const float nextFocalLength = AdjustedModelFocalLength(modelFocalLengthMm_, wheelDelta);
    distance_ *= nextFocalLength / modelFocalLengthMm_;
    modelFocalLengthMm_ = nextFocalLength;
}

float D3D11PreviewRenderer::ModelVerticalFov() const noexcept {
    return 2.0f * std::atan((kModelSensorHeightMm * 0.5f) / modelFocalLengthMm_);
}
void D3D11PreviewRenderer::FitImage2D(){if(mode_!=Mode::Image||image360_)return;imageZoom_=1.0f;imagePanX_=0.0f;imagePanY_=0.0f;}
void D3D11PreviewRenderer::SetImageActualSize(){if(mode_!=Mode::Image||image360_)return;imageZoom_=ImageActualZoom();ClampImagePan();}
bool D3D11PreviewRenderer::Image2DAtFit() const noexcept{return mode_==Mode::Image&&!image360_&&std::abs(imageZoom_-1.0f)<0.001f&&std::abs(imagePanX_)<0.001f&&std::abs(imagePanY_)<0.001f;}

bool D3D11PreviewRenderer::Image2DBounds(RECT& bounds) const noexcept {
    if (mode_ != Mode::Image || image360_ || !imageSRV_ ||
        imageWidth_ <= 0 || imageHeight_ <= 0 || width_ == 0 || height_ == 0) return false;
    const float width = static_cast<float>(width_);
    const float height = static_cast<float>(height_);
    const float fit = std::min(width / imageWidth_, height / imageHeight_);
    const float halfWidth = 0.5f * imageWidth_ * fit * imageZoom_;
    const float halfHeight = 0.5f * imageHeight_ * fit * imageZoom_;
    const float centerX = 0.5f * width - halfWidth * imagePanX_;
    const float centerY = 0.5f * height - halfHeight * imagePanY_;
    bounds = {static_cast<LONG>(std::floor(centerX - halfWidth)),
              static_cast<LONG>(std::floor(centerY - halfHeight)),
              static_cast<LONG>(std::ceil(centerX + halfWidth)),
              static_cast<LONG>(std::ceil(centerY + halfHeight))};
    return true;
}

bool D3D11PreviewRenderer::SetImage2DPresentationRect(const RECT& rect) noexcept {
    if (EqualRect(&image2DPresentationRect_, &rect)) return false;
    image2DPresentationRect_ = rect;
    return true;
}

bool D3D11PreviewRenderer::ToggleImageFitAndActual(int x,int y){
    if(mode_!=Mode::Image||image360_||imageWidth_<=0||imageHeight_<=0)return false;
    if(!Image2DAtFit()){FitImage2D();return true;}
    const float screenAspect=(float)std::max(1u,width_)/(float)std::max(1u,height_);const float imageAspect=(float)imageWidth_/(float)imageHeight_;
    float px=(2.0f*((float)x+0.5f)/(float)std::max(1u,width_))-1.0f;float py=(2.0f*((float)y+0.5f)/(float)std::max(1u,height_))-1.0f;
    if(screenAspect>imageAspect)px*=screenAspect/imageAspect;else py*=imageAspect/screenAspect;
    const float u=std::clamp(px*0.5f+0.5f,0.0f,1.0f),v=std::clamp(py*0.5f+0.5f,0.0f,1.0f);
    imageZoom_=ImageActualZoom();imagePanX_=u*2.0f-1.0f;imagePanY_=v*2.0f-1.0f;ClampImagePan();return true;
}
void D3D11PreviewRenderer::SetHdr360(bool enabled){if(mode_==Mode::Image&&imageHdr_&&imageSuggested360_)image360_=enabled;}
void D3D11PreviewRenderer::ToggleHdr360(){SetHdr360(!image360_);}

void D3D11PreviewRenderer::ComputeCamera(XMMATRIX&view,XMMATRIX&proj,XMVECTOR&eye)const{
    float aspect=(float)width_/(float)height_;float cp=cosf(pitch_),sp=sinf(pitch_),cy=cosf(yaw_),sy=sinf(yaw_);XMVECTOR target=XMLoadFloat3(&target_);XMVECTOR dir=XMVectorSet(cp*sy,sp,cp*cy,0);XMVECTOR baseEye=target-dir*distance_;XMMATRIX baseView=XMMatrixLookAtLH(baseEye,target,XMVectorSet(0,1,0,0));if(roll_!=0.0f){XMVECTOR modelCenter=XMVectorSet((boundsMin_.x+boundsMax_.x)*0.5f,(boundsMin_.y+boundsMax_.y)*0.5f,(boundsMin_.z+boundsMax_.z)*0.5f,1.0f);XMVECTOR centerView=XMVector3TransformCoord(modelCenter,baseView);const float anchorX=XMVectorGetX(centerView),anchorY=XMVectorGetY(centerView);view=baseView*XMMatrixTranslation(-anchorX,-anchorY,0.0f)*XMMatrixRotationZ(roll_)*XMMatrixTranslation(anchorX,anchorY,0.0f);eye=XMMatrixInverse(nullptr,view).r[3];}else{view=baseView;eye=baseEye;}const float radius=std::max(modelRadius_,1.0e-6f);const float closestSurface=distance_-radius*1.05f;const float minNear=std::max(radius*1.0e-4f,distance_*0.002f);const float nearZ=closestSurface>minNear?closestSurface:minNear;const float farZ=std::max(nearZ*1.01f,distance_+radius*1.10f);proj=XMMatrixPerspectiveFovLH(ModelVerticalFov(),aspect,nearZ,farZ);
}

bool D3D11PreviewRenderer::FocusAtScreen(int x,int y){
    if(mode_!=Mode::Model||!depth_||!pickDepth_||x<0||y<0||x>=(int)width_||y>=(int)height_)return false;
    if(msaaSamples_>1u){
        if(!depthSrv_||!depthResolveTex_||!depthResolveRtv_||!depthResolvePS_||!imageVS_)return false;
        ctx_->OMSetRenderTargets(1,depthResolveRtv_.GetAddressOf(),nullptr);
        ctx_->OMSetDepthStencilState(nullptr,0);
        ctx_->OMSetBlendState(nullptr,nullptr,0xffffffff);
        D3D11_VIEWPORT vp{};vp.Width=(float)width_;vp.Height=(float)height_;vp.MinDepth=0;vp.MaxDepth=1;
        ctx_->RSSetViewports(1,&vp);ctx_->RSSetState(raster_.Get());
        ctx_->IASetInputLayout(nullptr);ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(imageVS_.Get(),nullptr,0);ctx_->PSSetShader(depthResolvePS_.Get(),nullptr,0);
        ctx_->PSSetShaderResources(0,1,depthSrv_.GetAddressOf());
        ctx_->Draw(3,0);
        ID3D11ShaderResourceView* nullSrv=nullptr;ctx_->PSSetShaderResources(0,1,&nullSrv);
        ctx_->OMSetRenderTargets(0,nullptr,nullptr);
        ctx_->CopyResource(pickDepth_.Get(),depthResolveTex_.Get());
    }else{
        ctx_->CopyResource(pickDepth_.Get(),depth_.Get());
    }D3D11_MAPPED_SUBRESOURCE map{};if(FAILED(ctx_->Map(pickDepth_.Get(),0,D3D11_MAP_READ,0,&map)))return false;const uint8_t* row=(const uint8_t*)map.pData+(size_t)y*map.RowPitch;float z=*((const float*)row+x);ctx_->Unmap(pickDepth_.Get(),0);if(!(z>=0.0f&&z<0.999999f))return false;
    XMMATRIX view,proj;XMVECTOR eye;ComputeCamera(view,proj,eye);XMVECTOR screen=XMVectorSet((float)x,(float)y,z,1);XMVECTOR world=XMVector3Unproject(screen,0,0,(float)width_,(float)height_,0,1,proj,view,XMMatrixIdentity());XMVECTOR d=world-eye;float dist=XMVectorGetX(XMVector3Length(d));if(dist<1.0e-6f)return false;d=XMVectorScale(d,1.0f/dist);XMStoreFloat3(&target_,world);distance_=dist;XMFLOAT3 df{};XMStoreFloat3(&df,d);pitch_=asinf(std::clamp(df.y,-1.0f,1.0f));yaw_=atan2f(df.x,df.z);return true;
}

void D3D11PreviewRenderer::RenderEnvironmentBackground(){
    if(!envSRV_||!environmentEnabled_)return;
    if(materialPreview_&&!pbrPreviewState_.showEnvironmentBackground)return;
    ID3D11RenderTargetView* targetRtv = hdrColorRtv_ ? hdrColorRtv_.Get() : rtv_.Get();
    ctx_->OMSetRenderTargets(1,&targetRtv,nullptr);
    ctx_->OMSetDepthStencilState(nullptr,0);
    ctx_->OMSetBlendState(nullptr,nullptr,0xffffffff);
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(imageVS_.Get(),nullptr,0);
    ctx_->PSSetShader(imagePS_.Get(),nullptr,0);
    ctx_->PSSetShaderResources(0,1,envSRV_.GetAddressOf());
    ctx_->PSSetSamplers(0,1,environmentSampler_.GetAddressOf());
    ctx_->VSSetConstantBuffers(0,1,imageCB_.GetAddressOf());
    ctx_->PSSetConstantBuffers(0,1,imageCB_.GetAddressOf());
    const float rotation=materialPreview_?XMConvertToRadians(pbrPreviewState_.hdrRotationDeg):0.0f;
    const float intensity=materialPreview_?std::max(0.001f,pbrPreviewState_.environmentIntensity):1.0f;
    ImageCB cb{};
    cb.params0={yaw_+rotation,-pitch_,ModelVerticalFov(),-0.5f+std::log2(intensity)};
    cb.params1={(float)width_/(float)height_,envHeight_?((float)envWidth_/envHeight_):2.0f,1.0f,(float)envHeight_};
    cb.params2={1,1,0,0};
    cb.params4={advancedColorOutput_?1.0f:0.0f,0,0,roll_};
    cb.params5={hdrColorRtv_?1.0f:0.0f,0,0,0};
    D3D11_MAPPED_SUBRESOURCE map{};
    if(SUCCEEDED(ctx_->Map(imageCB_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))){std::memcpy(map.pData,&cb,sizeof(cb));ctx_->Unmap(imageCB_.Get(),0);}
    ctx_->Draw(3,0);
    ID3D11ShaderResourceView*nullSrv=nullptr;ctx_->PSSetShaderResources(0,1,&nullSrv);
}

void D3D11PreviewRenderer::RenderNeutralBackground(){
    ID3D11RenderTargetView* targetRtv = hdrColorRtv_ ? hdrColorRtv_.Get() : rtv_.Get();
    ctx_->OMSetRenderTargets(1,&targetRtv,nullptr);
    ctx_->OMSetDepthStencilState(nullptr,0);
    ctx_->OMSetBlendState(nullptr,nullptr,0xffffffff);
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(imageVS_.Get(),nullptr,0);
    ctx_->PSSetShader(imagePS_.Get(),nullptr,0);
    ID3D11ShaderResourceView* nullSrv=nullptr;ctx_->PSSetShaderResources(0,1,&nullSrv);
    ctx_->PSSetSamplers(0,1,environmentSampler_.GetAddressOf());
    ctx_->VSSetConstantBuffers(0,1,imageCB_.GetAddressOf());
    ctx_->PSSetConstantBuffers(0,1,imageCB_.GetAddressOf());
    ImageCB cb{};
    cb.params1={(float)width_/(float)height_,1.0f,2.0f,1.0f};
    cb.params3={0.0f,0.0f,0.0f,0.0f};
    cb.params4={advancedColorOutput_?1.0f:0.0f,0,0,0};
    cb.params5={hdrColorRtv_?1.0f:0.0f,0,0,0};
    D3D11_MAPPED_SUBRESOURCE map{};
    if(SUCCEEDED(ctx_->Map(imageCB_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))){std::memcpy(map.pData,&cb,sizeof(cb));ctx_->Unmap(imageCB_.Get(),0);}
    ctx_->Draw(3,0);
}

void D3D11PreviewRenderer::RenderPbrBackground(){
    if(!materialPreview_)return;
    ID3D11RenderTargetView* targetRtv = hdrColorRtv_ ? hdrColorRtv_.Get() : rtv_.Get();
    ctx_->OMSetRenderTargets(1,&targetRtv,nullptr);
    ctx_->OMSetDepthStencilState(nullptr,0);
    ctx_->OMSetBlendState(nullptr,nullptr,0xffffffff);
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(imageVS_.Get(),nullptr,0);
    ctx_->PSSetShader(imagePS_.Get(),nullptr,0);
    ID3D11ShaderResourceView* nullSrv=nullptr;ctx_->PSSetShaderResources(0,1,&nullSrv);
    ctx_->PSSetSamplers(0,1,environmentSampler_.GetAddressOf());
    ctx_->VSSetConstantBuffers(0,1,imageCB_.GetAddressOf());
    ctx_->PSSetConstantBuffers(0,1,imageCB_.GetAddressOf());
    const std::uint32_t rgb=pbrPreviewState_.customBackgroundRgb;
    ImageCB cb{};
    cb.params1={(float)width_/(float)height_,1.0f,2.0f,1.0f};
    cb.params3={static_cast<float>(pbrPreviewState_.background),
        static_cast<float>((rgb>>16u)&0xffu)/255.0f,
        static_cast<float>((rgb>>8u)&0xffu)/255.0f,
        static_cast<float>(rgb&0xffu)/255.0f};
    cb.params4={advancedColorOutput_?1.0f:0.0f,0,0,0};
    cb.params5={hdrColorRtv_?1.0f:0.0f,0,0,0};
    D3D11_MAPPED_SUBRESOURCE map{};
    if(SUCCEEDED(ctx_->Map(imageCB_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))){std::memcpy(map.pData,&cb,sizeof(cb));ctx_->Unmap(imageCB_.Get(),0);}
    ctx_->Draw(3,0);
}

void D3D11PreviewRenderer::RenderShadowPass(const XMFLOAT4& lightDir, XMMATRIX& outLightViewProj){
    outLightViewProj=XMMatrixIdentity();
    if(!shadowDsv_||!shadowVS_||!shadowCB_||!shadowRaster_||!vb_||!ib_||wireframe_)return;
    const XMVECTOR center=XMVectorSet(
        (boundsMin_.x+boundsMax_.x)*0.5f,
        (boundsMin_.y+boundsMax_.y)*0.5f,
        (boundsMin_.z+boundsMax_.z)*0.5f, 1.0f);
    const float r=std::max(modelRadius_*1.15f, 0.01f);
    XMVECTOR dir=XMVector3Normalize(XMVectorSet(lightDir.x,lightDir.y,lightDir.z,0.0f));
    if(XMVectorGetX(XMVector3LengthSq(dir))<1e-6f)dir=XMVector3Normalize(XMVectorSet(0.55f,-0.78f,0.72f,0.0f));
    const XMVECTOR lightEye=center-dir*(r*2.5f);
    const XMVECTOR up=(std::abs(XMVectorGetY(dir))>0.95f)?XMVectorSet(0,0,1,0):XMVectorSet(0,1,0,0);
    const XMMATRIX lightView=XMMatrixLookAtLH(lightEye,center,up);
    const XMMATRIX lightProj=XMMatrixOrthographicOffCenterLH(-r,r,-r,r,r*0.05f,r*5.0f);
    outLightViewProj=lightView*lightProj;

    D3D11_VIEWPORT svp{};svp.Width=(float)shadowMapSize_;svp.Height=(float)shadowMapSize_;svp.MinDepth=0;svp.MaxDepth=1;
    ctx_->OMSetRenderTargets(0,nullptr,shadowDsv_.Get());
    ctx_->ClearDepthStencilView(shadowDsv_.Get(),D3D11_CLEAR_DEPTH,1.0f,0);
    ctx_->RSSetViewports(1,&svp);
    ctx_->RSSetState(shadowRaster_.Get());
    ctx_->OMSetDepthStencilState(depthWriteState_.Get(),0);
    ctx_->OMSetBlendState(nullptr,nullptr,0xffffffff);
    UINT stride=sizeof(Vertex),offset=0;
    ctx_->IASetInputLayout(modelLayout_.Get());
    ctx_->IASetVertexBuffers(0,1,vb_.GetAddressOf(),&stride,&offset);
    ctx_->IASetIndexBuffer(ib_.Get(),DXGI_FORMAT_R32_UINT,0);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(shadowVS_.Get(),nullptr,0);
    ctx_->PSSetShader(nullptr,nullptr,0);
    ShadowCB scb{};XMStoreFloat4x4(&scb.lightViewProj,XMMatrixTranspose(outLightViewProj));
    D3D11_MAPPED_SUBRESOURCE map{};
    if(SUCCEEDED(ctx_->Map(shadowCB_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))){std::memcpy(map.pData,&scb,sizeof(scb));ctx_->Unmap(shadowCB_.Get(),0);}
    ctx_->VSSetConstantBuffers(0,1,shadowCB_.GetAddressOf());
    for(const auto&sm:submeshes_){
        const auto&mg=sm.materialIndex<materials_.size()?materials_[sm.materialIndex]:materials_.front();
        if((!materialPreview_&&modelMaterialPreset_!=ModelMaterialPreset::Original)||mg.data.alphaMode!=AlphaMode::Blend)ctx_->DrawIndexed(sm.indexCount,sm.indexStart,0);
    }
    ctx_->OMSetRenderTargets(0,nullptr,nullptr);
}

void D3D11PreviewRenderer::RenderPostProcess(){
    if(!rtv_||!hdrColor_||!postPS_||!postCB_||!imageVS_)return;
    ID3D11ShaderResourceView* srcSrv=nullptr;
    if(msaaSamples_>1u){
        if(!hdrResolved_||!hdrResolvedSrv_)return;
        ctx_->ResolveSubresource(hdrResolved_.Get(),0,hdrColor_.Get(),0,DXGI_FORMAT_R16G16B16A16_FLOAT);
        srcSrv=hdrResolvedSrv_.Get();
    }else{
        srcSrv=hdrColorSrv_.Get();
    }
    if(!srcSrv)return;
    ctx_->OMSetRenderTargets(1,rtv_.GetAddressOf(),nullptr);
    ctx_->OMSetDepthStencilState(nullptr,0);
    ctx_->OMSetBlendState(nullptr,nullptr,0xffffffff);
    D3D11_VIEWPORT vp{};vp.Width=(float)width_;vp.Height=(float)height_;vp.MinDepth=0;vp.MaxDepth=1;
    ctx_->RSSetViewports(1,&vp);ctx_->RSSetState(raster_.Get());
    ctx_->IASetInputLayout(nullptr);ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(imageVS_.Get(),nullptr,0);ctx_->PSSetShader(postPS_.Get(),nullptr,0);
    ctx_->PSSetShaderResources(0,1,&srcSrv);
    ctx_->PSSetSamplers(0,1,linearClampSampler_.GetAddressOf());
    PostCB pcb{};pcb.postParams={advancedColorOutput_?1.0f:0.0f,0.0f,0.0f,0.0f};
    D3D11_MAPPED_SUBRESOURCE map{};
    if(SUCCEEDED(ctx_->Map(postCB_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))){std::memcpy(map.pData,&pcb,sizeof(pcb));ctx_->Unmap(postCB_.Get(),0);}
    ctx_->PSSetConstantBuffers(0,1,postCB_.GetAddressOf());
    ctx_->Draw(3,0);
    ID3D11ShaderResourceView* nullSrv=nullptr;ctx_->PSSetShaderResources(0,1,&nullSrv);
}

void D3D11PreviewRenderer::Render() { Render(true); }

void D3D11PreviewRenderer::Render(bool present){
    if(!rtv_)return;
    const float bgSdr[4]={0.055f,0.058f,0.065f,1};
    const float bgHdr[4]={0.0017f,0.0019f,0.0024f,1};
    const float* bg=advancedColorOutput_?bgHdr:bgSdr;
    ctx_->ClearRenderTargetView(rtv_.Get(),bg);
    if(hdrColorRtv_){
        const float bgLin[4]={0.0017f,0.0019f,0.0024f,0.0f};
        ctx_->ClearRenderTargetView(hdrColorRtv_.Get(),bgLin);
    }
    if(dsv_)ctx_->ClearDepthStencilView(dsv_.Get(),D3D11_CLEAR_DEPTH,1.0f,0);
    D3D11_VIEWPORT vp{};vp.Width=(float)width_;vp.Height=(float)height_;vp.MinDepth=0;vp.MaxDepth=1;ctx_->RSSetViewports(1,&vp);ctx_->RSSetState(raster_.Get());
    if(mode_==Mode::Model&&vb_&&ib_){
        const bool materialOverride=!materialPreview_&&modelMaterialPreset_!=ModelMaterialPreset::Original;
        const ModelMaterialPresetParameters presetParameters=ModelMaterialParameters(modelMaterialPreset_);
        XMMATRIX view,proj;XMVECTOR eye;ComputeCamera(view,proj,eye);
        XMFLOAT3 eye3{};
        XMStoreFloat3(&eye3, eye);
        XMFLOAT4 lightDir{}, sideLight{}, backLight{};
        if (materialPreview_) {
            const float cosPitch = std::cos(lightPitch_);
            lightDir = {cosPitch * std::sin(lightYaw_), std::sin(lightPitch_),
                cosPitch * std::cos(lightYaw_), 0.0f};
        } else {
            const XMMATRIX rigToWorld = XMMatrixRotationRollPitchYaw(lightPitch_, lightYaw_, 0.0f)
                * XMMatrixTranspose(view);
            const auto light = [&](float x, float y, float z, float intensity) {
                const XMVECTOR direction = XMVector3Normalize(
                    XMVector3TransformNormal(XMVectorSet(x, y, z, 0.0f), rigToWorld));
                XMFLOAT4 result{};
                XMStoreFloat4(&result, XMVectorSetW(direction, intensity));
                return result;
            };
            lightDir = light(0.55f, -0.78f, 0.72f, 0.0f);
            sideLight = light(0.90f, 0.22f, -0.55f, 0.30f);
            backLight = light(0.45f, 0.75f, 0.85f, 0.40f);
        }

        XMMATRIX lightViewProj = XMMatrixIdentity();
        const bool shadowActive = shadowDsv_ && shadowSrv_ && !wireframe_;
        if (shadowActive) {
            RenderShadowPass(lightDir, lightViewProj);
        }
        ctx_->RSSetViewports(1,&vp);ctx_->RSSetState(raster_.Get());

        if(materialPreview_){
            if(envSRV_&&environmentEnabled_&&pbrPreviewState_.showEnvironmentBackground)RenderEnvironmentBackground();
            else RenderPbrBackground();
        }else if(envSRV_&&environmentEnabled_)RenderEnvironmentBackground();
        else RenderNeutralBackground();

        ID3D11RenderTargetView* sceneRtv = hdrColorRtv_ ? hdrColorRtv_.Get() : rtv_.Get();
        ctx_->OMSetRenderTargets(1,&sceneRtv,dsv_.Get());
        XMMATRIX vpM=XMMatrixTranspose(view*proj);
        XMMATRIX lvpM=XMMatrixTranspose(lightViewProj);
        UINT stride=sizeof(Vertex),offset=0;
        ctx_->IASetInputLayout(modelLayout_.Get());ctx_->IASetVertexBuffers(0,1,vb_.GetAddressOf(),&stride,&offset);ctx_->IASetIndexBuffer(ib_.Get(),DXGI_FORMAT_R32_UINT,0);ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ctx_->VSSetShader(modelVS_.Get(),nullptr,0);ctx_->PSSetShader(modelPS_.Get(),nullptr,0);ctx_->VSSetConstantBuffers(0,1,modelCB_.GetAddressOf());ctx_->PSSetConstantBuffers(0,1,modelCB_.GetAddressOf());

        const bool quadWireOverlay = wireframe_ && wireEdgeIb_ && wireEdgeIndexCount_ >= 2u && wireLinePS_ &&
                                     wireSolidRaster_ && wireSolidRasterCull_ && depthReadLeState_;
        const bool iblReady = (irradianceSrv_ && prefilterSrv_ && brdfLutSrv_);
        auto draw=[&](const SubmeshData&sm){
            const PreparedMaterial&mg=sm.materialIndex<materials_.size()?materials_[sm.materialIndex]:materials_.front();const auto&m=mg.data;
            ID3D11RasterizerState* rsState = nullptr;
            if (quadWireOverlay) {
                rsState = m.doubleSided ? wireSolidRaster_.Get() : wireSolidRasterCull_.Get();
            } else if (wireframe_) {
                rsState = m.doubleSided ? wireRaster_.Get() : wireRasterCull_.Get();
            } else {
                rsState = m.doubleSided ? raster_.Get() : rasterCull_.Get();
            }
            ctx_->RSSetState(rsState);
            ModelCB cb{};XMStoreFloat4x4(&cb.viewProj,vpM);XMStoreFloat4x4(&cb.lightViewProj,lvpM);
            cb.cameraPos={eye3.x,eye3.y,eye3.z,1};cb.lightDir=lightDir;cb.baseColorFactor=materialOverride
                ?XMFLOAT4{presetParameters.red,presetParameters.green,presetParameters.blue,1.0f}:m.baseColor;
            cb.sideLight=sideLight;cb.backLight=backLight;
            cb.shadingParams.x = 0.0f;
            cb.shadingParams.y = materialOverride ? presetParameters.subsurface : 0.0f;
            cb.shadowParams = {
                shadowActive ? 1.0f : 0.0f,
                1.0f / static_cast<float>(std::max(1u, shadowMapSize_)),
                materialPreview_ ? 0.0018f : 0.00045f,
                iblReady ? 1.0f : 0.0f
            };
            const float metallicFactor=materialOverride?presetParameters.metallic:(materialPreview_&&!mg.metallic?std::clamp(pbrPreviewState_.scalarMetallic,0.0f,1.0f):m.metallic);
            cb.pbrParams=materialOverride?XMFLOAT4{metallicFactor,presetParameters.roughness,1.0f,0.0f}:XMFLOAT4{metallicFactor,m.roughness,m.ao,m.normalScale};
            cb.extraParams=materialOverride?XMFLOAT4{0.0f,1.0f,static_cast<float>(AlphaMode::Opaque),0.5f}:XMFLOAT4{m.heightScale,m.opacity,static_cast<float>(m.alphaMode),m.alphaCutoff};
            cb.texFlags0=materialOverride?XMFLOAT4{}:XMFLOAT4{mg.baseColor?1.0f:0.0f,mg.normal?1.0f:0.0f,mg.roughness?1.0f:0.0f,mg.metallic?1.0f:0.0f};
            cb.texFlags1=materialOverride?XMFLOAT4{0.0f,0.0f,0.0f,(envSRV_&&environmentEnabled_)?1.0f:0.0f}:XMFLOAT4{mg.ao?1.0f:0.0f,mg.height?1.0f:0.0f,mg.opacity?1.0f:0.0f,(envSRV_&&environmentEnabled_)?1.0f:0.0f};
            const TextureSamplingData* sampling[7]={&m.baseColorSampling,&m.normalSampling,&m.roughnessSampling,&m.metallicSampling,&m.aoSampling,&m.heightSampling,&m.opacitySampling};
            for(int i=0;i<7;++i){const auto&sp=*sampling[i];cb.uvOS[i]={sp.offset.x,sp.offset.y,sp.scale.x,sp.scale.y};cb.uvRC[i]={cosf(sp.rotation),sinf(sp.rotation),(float)sp.texCoord,i==1?m.normalYSign:(float)sp.channel};}
            cb.viewParams={advancedColorOutput_?1.0f:0.0f,materialPreview_?static_cast<float>(pbrPreviewState_.viewMode):0.0f,materialPreview_?std::clamp(pbrPreviewState_.uvTiling,0.1f,32.0f):1.0f,materialPreview_?std::max(0.0f,pbrPreviewState_.lightIntensity):1.0f};
            cb.environmentParams={materialPreview_?XMConvertToRadians(pbrPreviewState_.hdrRotationDeg):0.0f,materialPreview_?std::max(0.0f,pbrPreviewState_.environmentIntensity):1.0f,materialPreview_?std::clamp(pbrPreviewState_.displacementScale,0.0f,0.5f):0.0f,materialPreview_?1.0f:0.0f};
            D3D11_MAPPED_SUBRESOURCE map{};if(SUCCEEDED(ctx_->Map(modelCB_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))){std::memcpy(map.pData,&cb,sizeof(cb));ctx_->Unmap(modelCB_.Get(),0);}
            ID3D11ShaderResourceView* srvs[12]={mg.baseColor.Get(),mg.normal.Get(),mg.roughness.Get(),mg.metallic.Get(),mg.ao.Get(),mg.height.Get(),mg.opacity.Get(),envSRV_.Get(),irradianceSrv_.Get(),prefilterSrv_.Get(),brdfLutSrv_.Get(),shadowActive?shadowSrv_.Get():nullptr};
            ctx_->PSSetShaderResources(0,12,srvs);
            ID3D11SamplerState* samplers[11]={MaterialSampler(m.baseColorSampling),MaterialSampler(m.normalSampling),MaterialSampler(m.roughnessSampling),MaterialSampler(m.metallicSampling),MaterialSampler(m.aoSampling),MaterialSampler(m.heightSampling),MaterialSampler(m.opacitySampling),environmentSampler_.Get(),iblSampler_.Get(),linearClampSampler_.Get(),shadowSampler_.Get()};
            ctx_->PSSetSamplers(0,11,samplers);
            ID3D11ShaderResourceView* vsHeight=mg.height.Get();ctx_->VSSetShaderResources(5,1,&vsHeight);ID3D11SamplerState* vsHeightSampler=MaterialSampler(m.heightSampling);ctx_->VSSetSamplers(5,1,&vsHeightSampler);
            ctx_->DrawIndexed(sm.indexCount,sm.indexStart,0);
        };
        ctx_->OMSetDepthStencilState(depthWriteState_.Get(),0);ctx_->OMSetBlendState(nullptr,nullptr,0xffffffff);for(const auto&sm:submeshes_){const auto&mg=sm.materialIndex<materials_.size()?materials_[sm.materialIndex]:materials_.front();if(materialOverride||mg.data.alphaMode!=AlphaMode::Blend)draw(sm);}
        std::vector<const SubmeshData*> transparent;if(!materialOverride){for(const auto&sm:submeshes_){const auto&mg=sm.materialIndex<materials_.size()?materials_[sm.materialIndex]:materials_.front();if(mg.data.alphaMode==AlphaMode::Blend)transparent.push_back(&sm);}}std::sort(transparent.begin(),transparent.end(),[&](const SubmeshData*a,const SubmeshData*b){auto dist=[&](const SubmeshData*s){float x=s->center.x-eye3.x,y=s->center.y-eye3.y,z=s->center.z-eye3.z;return x*x+y*y+z*z;};return dist(a)>dist(b);});if(!transparent.empty()){const float blendFactor[4]={0,0,0,0};ctx_->OMSetDepthStencilState(depthReadState_.Get(),0);ctx_->OMSetBlendState(alphaBlendState_.Get(),blendFactor,0xffffffff);for(const auto*sm:transparent)draw(*sm);}
        if (quadWireOverlay) {
            ModelCB wireCb{};
            XMStoreFloat4x4(&wireCb.viewProj, vpM);
            XMStoreFloat4x4(&wireCb.lightViewProj, XMMatrixIdentity());
            D3D11_MAPPED_SUBRESOURCE wmap{};
            if (SUCCEEDED(ctx_->Map(modelCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &wmap))) {
                std::memcpy(wmap.pData, &wireCb, sizeof(wireCb));
                ctx_->Unmap(modelCB_.Get(), 0);
            }
            const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            ctx_->RSSetState(raster_.Get());
            ctx_->OMSetDepthStencilState(depthReadLeState_.Get(), 0);
            ctx_->OMSetBlendState(alphaBlendState_.Get(), blendFactor, 0xffffffff);
            ctx_->IASetIndexBuffer(wireEdgeIb_.Get(), DXGI_FORMAT_R32_UINT, 0);
            ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
            ctx_->VSSetShader(modelVS_.Get(), nullptr, 0);
            ctx_->PSSetShader(wireLinePS_.Get(), nullptr, 0);
            ctx_->DrawIndexed(wireEdgeIndexCount_, 0u, 0);
        }
        ID3D11ShaderResourceView*nulls[12]={};ctx_->PSSetShaderResources(0,12,nulls);ID3D11ShaderResourceView* nullVs=nullptr;ctx_->VSSetShaderResources(5,1,&nullVs);ctx_->OMSetBlendState(nullptr,nullptr,0xffffffff);
        if(hdrColorRtv_) RenderPostProcess();
    } else if (mode_ == Mode::Image && imageSRV_) {
        ctx_->OMSetRenderTargets(1, rtv_.GetAddressOf(), nullptr);
        ctx_->OMSetDepthStencilState(nullptr, 0);
        ctx_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx_->IASetInputLayout(nullptr);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(imageVS_.Get(), nullptr, 0);
        ctx_->PSSetShader(imagePS_.Get(), nullptr, 0);
        ctx_->PSSetShaderResources(0, 1, imageSRV_.GetAddressOf());
        ctx_->PSSetSamplers(0, 1, environmentSampler_.GetAddressOf());
        ctx_->VSSetConstantBuffers(0, 1, imageCB_.GetAddressOf());
        ctx_->PSSetConstantBuffers(0, 1, imageCB_.GetAddressOf());
        ImageCB cb{};
        cb.params0 = {imageYaw_, imagePitch_, XMConvertToRadians(imageFov_), 0.0f};
        cb.params1 = {static_cast<float>(width_) / height_, static_cast<float>(imageWidth_) / imageHeight_,
            image360_ ? 1.0f : 0.0f, static_cast<float>(imageHeight_)};
        cb.params2 = {imageHdr_ ? 1.0f : 0.0f, imageZoom_, imagePanX_, imagePanY_};
        cb.params4 = {advancedColorOutput_ ? 1.0f : 0.0f, kFlatCanvasGray, 0.0f, image360_ ? imageRoll_ : 0.0f};
        cb.params5 = {0.0f, 0.0f, 0.0f, 0.0f};
        if (!image360_ && !IsRectEmpty(&image2DPresentationRect_)) {
            const auto& rect = image2DPresentationRect_;
            cb.params3 = {static_cast<float>(rect.left), static_cast<float>(rect.top),
                static_cast<float>(rect.right - rect.left), static_cast<float>(rect.bottom - rect.top)};
            cb.params4.z = 1.0f;
        }
        D3D11_MAPPED_SUBRESOURCE map{};
        if (SUCCEEDED(ctx_->Map(imageCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) {
            std::memcpy(map.pData, &cb, sizeof(cb));
            ctx_->Unmap(imageCB_.Get(), 0);
        }
        ctx_->Draw(3, 0);
        ID3D11ShaderResourceView* nullSrv = nullptr;
        ctx_->PSSetShaderResources(0, 1, &nullSrv);
    }
    if(present) swap_->Present(1,0);
}


} // namespace qiewer::preview
