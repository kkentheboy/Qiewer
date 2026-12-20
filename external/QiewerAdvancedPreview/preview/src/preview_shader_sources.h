#pragma once

namespace qiewer::preview::shader_source {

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
    float ndotl = dot(N, L);
    if (ndotl <= 0.0) return 0.18;
    float3 proj = shadowPos.xyz / max(shadowPos.w, 1e-6);
    float2 uv = float2(proj.x * 0.5 + 0.5, -proj.y * 0.5 + 0.5);
    if (any(uv < 0.001) || any(uv > 0.999) || proj.z <= 0.0 || proj.z >= 1.0) return 1.0;
    float sinTheta = sqrt(saturate(1.0 - ndotl * ndotl));
    float bias = shadowParams.z * (0.8 + 2.2 * sinTheta / max(ndotl, 0.20));
    float depth = proj.z - min(bias, 0.015);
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
    bool xrayMode = shadingParams.x > 0.0;
    if (!xrayMode) {
        if(extraParams.z>0.5 && extraParams.z<1.5 && alpha<extraParams.w) discard;
        if(extraParams.z<1.5) alpha=1.0;
        else if(alpha<0.003) discard;
    } else {
        alpha = saturate(shadingParams.x);
    }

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
    // Compute IBL/ambient before Skin subsurface scattering so dermal absorption
    // also tempers sky fill on the terminator and shadow side.
    if(texFlags1.w>0.5){
        float3 Fenv=fresnelSchlickRoughness(NdotV,F0,rough);
        float3 kD=(1.0-Fenv)*(1.0-metallic);
        float3 R=reflect(-V,N);
        float envScale=max(environmentParams.y,0.0);
        // Model3D sky HDRIs are brighter than the 3-light rig; attenuate diffuse IBL
        // so key-to-shadow form and SSS contrast are preserved while keeping reflections.
        float diffScale=environmentParams.w>0.5?envScale:envScale*0.22;
        float specScale=environmentParams.w>0.5?envScale:envScale*0.55;
        if(shadowParams.w>0.5){
            float3 rotN=rotateEnvDir(N);
            float3 rotR=rotateEnvDir(R);
            float3 irradiance=irradianceCube.Sample(iblSamp,rotN).rgb;
            float3 prefiltered=prefilterCube.SampleLevel(iblSamp,rotR,rough*4.0).rgb;
            float2 brdf=brdfLut.SampleLevel(brdfSamp,float2(NdotV,rough),0.0).rg;
            color+=(kD*irradiance*base.rgb*diffScale + prefiltered*(Fenv*brdf.x+brdf.y)*specScale)*ao;
        } else {
            float3 diffEnv=envTex.SampleLevel(envSamp,envUv(N),min(7.0,rough*6.0)).rgb;
            float3 specEnv=envTex.SampleLevel(envSamp,envUv(R),rough*7.0).rgb;
            color+=(kD*base.rgb*diffEnv*0.42*diffScale + specEnv*Fenv*0.65*specScale)*ao;
        }
    } else {
        // Keep the unlit side readable without filling in model cavities.
        // Material preview retains its independently controlled lighting.
        float ambient = environmentParams.w > 0.5
            ? 0.10+0.08*(1.0-rough) : 0.03+0.025*(1.0-rough);
        if (xrayMode) ambient = max(ambient, 0.22);
        color+=base.rgb*ambient*ao;
    }
    // Warm wrapped diffuse softens the Skin preset's direct-light terminator.
    // These angular terms are a real-time thin-surface approximation, not volumetric SSS.
    if(shadingParams.y>0.0){
        float skinStrength=saturate(shadingParams.y);
        float keyIntensity=max(viewParams.w,0.0);
        float nDotL=dot(N,Lkey);
        float lambertKey=max(nDotL,0.0);
        float wrappedDiffuse=saturate((nDotL+0.42)/1.42);
        float extraWrap=max(wrappedDiffuse-lambertKey,0.0);
        float terminatorBand=smoothstep(-0.36,-0.02,nDotL)*(1.0-smoothstep(0.05,0.36,nDotL));
        float3 scatterTint=float3(0.95,0.09,0.035);
        float smoothKeyShadow=lerp(1.0,keyShadow,smoothstep(0.0,0.25,nDotL));
        float shadowAtten=lerp(0.65,1.0,smoothKeyShadow);
        // Keep the shadow body grounded so AgX preserves warm translucent red
        // at the terminator and SSS bleed edges without turning neon or flat.
        float shadowDrop=smoothstep(-0.22,0.22,0.12-nDotL)*skinStrength;
        color*=lerp(1.0,0.38,shadowDrop);
        float bandMask=saturate(terminatorBand*1.05*skinStrength);
        color.g*=lerp(1.0,0.40,bandMask);
        color.b*=lerp(1.0,0.34,bandMask);
        color+=scatterTint*(0.16*extraWrap+0.40*terminatorBand)*skinStrength*keyIntensity*shadowAtten;
        float3 keyTransDir=normalize(-Lkey+N*0.25);
        float backscatter=pow(saturate(dot(V,keyTransDir)),3.5)*pow(saturate(1.0-NdotV),1.8)*keyIntensity;
        if(environmentParams.w<0.5 && backLight.w>0.0){
            float3 backTransDir=normalize(-backLight.xyz+N*0.25);
            backscatter+=pow(saturate(dot(V,backTransDir)),3.5)*pow(saturate(1.0-NdotV),1.8)*backLight.w*0.85;
        }
        color+=scatterTint*0.38*backscatter*skinStrength;
    }
    if (xrayMode) {
        color = lerp(color, float3(0.11, 0.12, 0.21), 0.18);
    }
    return float4(max(color,0.0),alpha);
}
)";

static const char* kWireLineShader = R"(
float4 PSMain() : SV_TARGET {
    return float4(0.0, 0.0, 0.0, 0.58);
}
)";

static const char* kWireDotShader = R"(
cbuffer WireDotCB : register(b0) {
    float4x4 viewProj;
    float4 dotParams; // xy: invViewport (1/w, 1/h), z: halfSizePx, w: alpha
};
struct VSIn {
    float3 pos:POSITION;
    float3 normal:NORMAL;
    float2 uv0:TEXCOORD0;
    float2 uv1:TEXCOORD1;
    float4 tangent:TANGENT;
};
struct GSIn {
    float4 pos:SV_POSITION;
};
struct PSIn {
    float4 pos:SV_POSITION;
};
GSIn VSMain(VSIn i) {
    GSIn o;
    o.pos = mul(float4(i.pos, 1.0), viewProj);
    return o;
}
[maxvertexcount(4)]
void GSMain(point GSIn input[1], inout TriangleStream<PSIn> stream) {
    float4 p = input[0].pos;
    if (p.w <= 1e-4) return;
    p.z = max(0.0, p.z - 0.00018 * p.w);
    float2 offset = dotParams.xy * (dotParams.z * 2.0 * p.w);
    PSIn o;
    o.pos = float4(p.x - offset.x, p.y - offset.y, p.z, p.w); stream.Append(o);
    o.pos = float4(p.x - offset.x, p.y + offset.y, p.z, p.w); stream.Append(o);
    o.pos = float4(p.x + offset.x, p.y - offset.y, p.z, p.w); stream.Append(o);
    o.pos = float4(p.x + offset.x, p.y + offset.y, p.z, p.w); stream.Append(o);
}
float4 PSMain(PSIn i) : SV_TARGET {
    return float4(0.0, 0.0, 0.0, dotParams.w);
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
    float4 postParams; // x: scRGB HDR active, y: skin SSS strength, zw: 1/w, 1/h
};
Texture2D<float4> hdrTex : register(t0);
Texture2D<float> depthTex : register(t1);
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
    if (postParams.y > 0.0) {
        float centerDepth = depthTex.SampleLevel(postSamp, i.uv, 0.0);
        if (centerDepth < 0.9999) {
            float strength = saturate(postParams.y);
            float2 texel = postParams.zw;
            float maxRadPx = 34.0 * max(0.75, (1.0 / max(texel.y, 1e-6)) / 900.0);
            float centerInvZ = max(1.0 - centerDepth, 1e-4);
            // Per-pixel rotated 16-tap Vogel spiral with Gaussian falloff removes the
            // discrete ring/echo lines that fixed multi-ring kernels leave on flat faces.
            float jitter = frac(52.9829189 * frac(dot(floor(i.pos.xy), float2(0.06711056, 0.00583715)))) * 6.2831853;
            const float kGoldenAngle = 2.39996323;
            float3 sssSum = 0.0;
            float wSum = 0.0;
            [unroll]
            for (int ti = 0; ti < 16; ++ti) {
                float u = (float(ti) + 0.5) / 16.0;
                float rNorm = sqrt(u);
                float theta = float(ti) * kGoldenAngle + jitter;
                float2 suv = i.uv + float2(cos(theta), sin(theta)) * texel * (rNorm * maxRadPx);
                float sDepth = depthTex.SampleLevel(postSamp, suv, 0.0);
                float sInvZ = max(1.0 - sDepth, 1e-4);
                float relDiff = abs(sInvZ - centerInvZ) / centerInvZ;
                float geomMask = (sDepth < 0.9999) ? (1.0 - smoothstep(0.22, 0.65, relDiff)) : 0.0;
                float w = exp(-rNorm * rNorm * 3.2) * geomMask;
                sssSum += min(max(hdrTex.SampleLevel(postSamp, suv, 0.0).rgb, 0.0), 4.0) * w;
                wSum += w;
            }
            if (wSum > 1e-4) {
                float3 scattered = sssSum / wSum;
                float curLum = dot(lin, float3(0.2126, 0.7152, 0.0722));
                float scatLum = dot(scattered, float3(0.2126, 0.7152, 0.0722));
                float bleed = max(scatLum - curLum, 0.0);
                // Soft warm subdermal bleed so AgX preserves organic translucent
                // red along lit corners and shadow edges instead of turning neon.
                float bleedMask = saturate(bleed * 2.2 * strength);
                lin.g *= lerp(1.0, 0.42, bleedMask);
                lin.b *= lerp(1.0, 0.35, bleedMask);
                lin += float3(0.95, 0.09, 0.04) * (bleed * 1.15 * strength);
            }
        }
    }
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

} // namespace qiewer::preview::shader_source
