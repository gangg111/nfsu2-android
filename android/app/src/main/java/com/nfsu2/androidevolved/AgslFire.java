package com.nfsu2.androidevolved;

import android.graphics.Paint;
import android.graphics.RuntimeShader;

/**
 * Blue nitrous fire computed per pixel (layered value noise scrolling upwards, mapped from navy through
 * blue and cyan to a white core) with the activation burst: a spiky front grows from the pedal's centre
 * and floods it in {@code D} ms behind a white flash. Output is premultiplied and transparent outside the
 * burst, so the pedal drawn underneath shows through while the fire spreads. Android 13+ only (AGSL).
 */
final class AgslFire {
    private static final String SRC =
        "uniform float4 A;uniform float T;uniform float B;uniform float D;\n" +
        "float h(float2 p){return fract(sin(dot(p,float2(127.1,311.7)))*43758.5453);}\n" +
        "float n(float2 p){float2 i=floor(p);float2 f=fract(p);f=f*f*(3.0-2.0*f);\n" +
        " return mix(mix(h(i),h(i+float2(1,0)),f.x),mix(h(i+float2(0,1)),h(i+float2(1,1)),f.x),f.y);}\n" +
        "float fbm(float2 p){float s=0.0;float a=0.5;for(int i=0;i<5;i++){s+=a*n(p);\n" +
        " p=float2(1.6*p.x-1.2*p.y,1.2*p.x+1.6*p.y);a*=0.5;}return s;}\n" +
        "half4 main(float2 c){\n" +
        " float2 p=float2((c.x-A.x)/A.z,1.0-(c.y-A.y)/A.w);\n" +
        " float q=fbm(float2(p.x*3.0,p.y*2.2-T*2.6));\n" +
        " float q2=fbm(float2(p.x*6.0+q,p.y*4.0-T*4.0));\n" +
        " float i=clamp(1.25-p.y*1.15+(q*0.9+q2*0.5-0.7)-abs(p.x-0.5)*0.9,0.0,1.0);\n" +
        " float3 fire=mix(float3(0.02,0.05,0.16),float3(0.05,0.25,0.85),smoothstep(0.0,0.35,i));\n" +
        " fire=mix(fire,float3(0.3,0.75,1.0),smoothstep(0.35,0.7,i));\n" +
        " fire=mix(fire,float3(0.92,0.98,1.0),smoothstep(0.72,0.95,i));\n" +
        " float e=clamp(B/D,0.0,1.0);float k=1.0-e;float ee=1.0-k*k*k;\n" +
        " float2 d=(c-(A.xy+A.zw*0.5))/A.w*0.92;\n" +
        " float ang=atan(d.y,d.x);\n" +
        " float rad=ee*0.75*(0.82+0.18*sin(14.0*ang+T*20.0)+0.1*fbm(float2(ang*3.0,T*8.0)));\n" +
        " float L=length(d);\n" +
        " float m=1.0-smoothstep(rad-0.03,rad,L);\n" +
        " float fl=k*exp(-L*7.0)*1.4;\n" +
        " float3 col=min(fire*m+float3(0.85,0.95,1.0)*fl,float3(1.0));\n" +
        " return half4(half3(col),half(clamp(m+fl,0.0,1.0)));\n" +
        "}\n";

    private final RuntimeShader shader = new RuntimeShader(SRC);
    final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

    AgslFire() { paint.setShader(shader); }

    /** Pedal rectangle in the canvas' local units, time in seconds, ms since activation, burst length in ms. */
    Paint update(float left, float top, float width, float height, float seconds, float sinceMs, float burstMs) {
        shader.setFloatUniform("A", left, top, width, height);
        shader.setFloatUniform("T", seconds);
        shader.setFloatUniform("B", sinceMs);
        shader.setFloatUniform("D", burstMs);
        paint.setShader(shader);
        return paint;
    }
}
