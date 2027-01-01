// weighted_transparent_resolve.hlsl — 순서 무관 반투명의 합성입니다. 가중 누적 패스(`_type="WeightedTransparent"`)가 쓴 두 첨부를 평균 색으로 풀어 장면 색 위에 프리멀티플라이로 섞는다.
// 누적 rgb 는 알파 · 무게를 곱한 색의 합, a 는 투과율의 곱이고 무게 r 은 알파 · 무게의 합이다(binding_output.hlsli SurfaceOutput). 예: engine/pipelines/forward/forward_order_independent_pipeline.xml.
// 칸은 첨부 이름으로 PassCB 끝에 적는다. 에뮬 백엔드는 두 입력을 머티리얼 칸 0 · 1 에 건다.
#if !defined( MATERIAL_TEXTURE_COUNT )
    #define MATERIAL_TEXTURE_COUNT 2
#endif
#define SW_PASS_CB_USER_PARAMS           \
    uint g_TransparentAccumulationIndex; \
    uint g_TransparentWeightIndex;
#include "binding/binding.hlsli"
#include "common/fullscreen.hlsli"

struct ResolveOutput
{
    float4 _color : SV_TARGET0;
#if defined( SW_PASS_REACTIVE )
    float4 _reactive : SV_TARGET1; // 합성한 덮임을 반응 마스크에 쌓는다(TranslucentHistory::packReactive)
#endif
};

// shortcut: 순서 무관 반투명은 속도를 쓰지 않고 반응 마스크만 낸다 — 누적 패스에는 앞 층이 없어 덮어쓸 속도를 고를 수 없다. 빠른 OIT 물체의 잔상이 보이면 누적 패스에 속도 가중 합을 더한다.
ResolveOutput PSMain( PSInput input )
{
    const float4 accumulation = PassTexture::sampleNamed( g_TransparentAccumulationIndex, input._uv );
    const float  weight       = PassTexture::sampleNamed( g_TransparentWeightIndex, input._uv ).r;
    const float  coverage     = saturate( 1.0f - accumulation.a );
    // 무게가 0 인 색은 겹침 보기 모드(Overdraw)가 알파 0 으로 더한 값이다 — 덮은 비율도 0 이라 장면 색에 그대로 더해진다. 아무것도 없는 픽셀은 0 을 더한다.
    const float3  color = weight > 1e-5f ? accumulation.rgb / max( weight, 1e-5f ) * coverage : accumulation.rgb;
    ResolveOutput output;
    output._color = float4( color, coverage );
#if defined( SW_PASS_REACTIVE )
    output._reactive = TranslucentHistory::packReactive( coverage );
#endif
    return output;
}
