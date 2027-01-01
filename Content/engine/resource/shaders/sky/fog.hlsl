/**
 * fog.hlsl — 높이 · 거리 지수 안개 패스(Fog).
 *
 * 입력은 장면 깊이(SceneDepth)뿐이고, 출력은 앞 패스가 칠한 색 첨부 **위에 블렌드**한다(PSO 블렌드: 색 One, 알파 InvSourceAlpha — 프리멀티플라이).
 * 그래서 이 셰이더가 내는 값은 (안개색 × 불투명도, 불투명도)이고, 결과 = 안개색 × 불투명도 + 장면 × (1 - 불투명도)다. 장면 색을 읽지 않으므로 복사 첨부가 없다.
 * 불투명 · 하늘을 그린 뒤, 반투명 앞에 둔다 — 반투명 · 입자 · 물은 깊이를 쓰지 않아 자기 셰이더에서 안개를 입는다(sky/scene_fog.hlsli). 하늘 픽셀(깊이 1)에는 안개를 입히지 않는다(대기 산란이 자기 안개를 낸다).
 *
 * 평범한 안개: FogMath(fog_common.hlsli)가 시선 위 광학 두께를 구해 불투명도 = min( 최대 불투명도, 1 - exp( -광학 두께 ) )를 낸다. 색은 안개 색에
 * 방향광 쪽 시선의 산란(g_FogInscatter — 색 × 세기, 지수)을 더한 것이다. 눈은 g_InvViewProj 로 구한다 — (0, 0, 1, 0) 의 역투영이 눈의 동차 좌표(원근)이고,
 * w 가 0 이면 직교라 화면 점의 가까운 면 점이 시선 원점이다.
 *
 * 볼륨 안개(g_FogVolumeParams.x = 1, 이 뷰에서 froxel 패스 volumetric_fog.hlsl 이 돈 프레임): froxel 누적(역할 FogVolume, float4 = 산란 rgb, 투과율 a)에서 이 픽셀의 시선 거리까지의
 * 누적 값을 읽는다(화면 칸 쌍선형 × 거리 조각 선형). 볼륨 거리 밖은 평범한 안개 식으로 이어 붙인다. 볼륨이 안개 색을 앰비언트로 이미 포함하므로 안쪽 구간에서 평범한 안개를 더하지 않는다.
 * 표면 값 보기 모드(Normals · Depth · Overdraw)와 와이어프레임은 C++ 가 이 패스를 그리지 않는다(값 위를 덮는다). 후처리를 끈 뷰(CCTV)도 안개는 그린다 — 장면의 일이다.
 *
 * 진단 보기(g_FogDebugParams.x, C++ FrameFog::makeDebugParams — 볼륨이 켜진 주 시점에서만 0 이 아니다): 1 비교는 화면 uv.x 가 경계(z) 오른쪽인 픽셀을 평범한 안개로 그려
 * 같은 프레임 · 같은 설정의 두 결과를 나란히 보인다. 2 · 3 은 froxel 단면 — y 번째 거리 조각까지 누적한 산란(rgb, x/(1+x) 로 눌러 보인다) 또는 투과율을 화면 칸 그대로 불투명하게 낸다.
 *
 * 공중 원근(하늘이 대기 모드인 뷰 — 대기 LUT 의 SkyAerialPerspective): 안개 뒤에 겹친다(SceneFog::applyAerialPerspective). 안개가 없는 뷰도 이 패스가 공중 원근만 그린다(C++ `executeFogPass`(FogPassExecutor.cpp)).
 *
 * 바인딩 계약: 엔진 상수 g_FogColorDensity · g_FogHeightParams · g_FogInscatter · g_FogVolumeParams · g_FogDebugParams, 장면 깊이(역할 SceneDepth), 공중 원근 LUT(역할 SkyAerialPerspective, 선택),
 * froxel 누적(역할 FogVolume, 볼륨이 켜진 뷰만 걸린다).
 */
#include "binding/binding.hlsli"
#include "common/fullscreen.hlsli"
#include "sky/scene_fog.hlsli"

/** @brief 진단 보기 번호입니다(`FogDebugView` 순서). */
static const uint kFogDebugCompare       = 1u;
static const uint kFogDebugScattering    = 2u;
static const uint kFogDebugTransmittance = 3u;

float4 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    // froxel 단면 — 볼륨이 켜진 주 시점에서만 0 이 아니다(C++ 가 꺼진 뷰에서는 0 을 준다). 하늘까지 화면 전체를 칸 그대로 덮는다.
    const uint debugView = (uint)( g_FogDebugParams.x + 0.5f );
    SW_BRANCH if ( debugView >= kFogDebugScattering && g_FogVolumeParams.x > 0.5f )
    {
        const float4 column = SceneFog::sampleVolumeColumn( input._uv, (int)( g_FogDebugParams.y + 0.5f ) );
        const float3 shown  = debugView == kFogDebugTransmittance ? column.aaa : column.rgb / ( 1.0f + column.rgb );
        return float4( shown, 1.0f );
    }

    const float  deviceDepth = PassTexture::sampleDepthPoint( input._uv ).r;
    const float2 ndcXy       = input._uv * float2( 2.0f, -2.0f ) + float2( -1.0f, 1.0f );

    // 시선 — 원근은 눈에서, 직교는 화면 점의 가까운 면 점에서 쏜다.
    const float4 farHomogeneous     = mul( float4( ndcXy, 1.0f, 1.0f ), g_InvViewProj );
    const float4 surfaceHomogeneous = mul( float4( ndcXy, deviceDepth, 1.0f ), g_InvViewProj );
    const float3 farPoint           = farHomogeneous.xyz / farHomogeneous.w;
    const float3 surfacePoint       = surfaceHomogeneous.xyz / surfaceHomogeneous.w;
    const float3 origin             = SceneFog::computeRayOrigin( ndcXy );
    const float3 direction          = normalize( farPoint - origin );

    // 비교 보기는 경계 오른쪽을 평범한 안개(볼륨 거리 0)로 그린다 — 같은 상수 · 같은 깊이라 차이는 볼륨뿐이다.
    const bool   bCompareRight = debugView == kFogDebugCompare && input._uv.x >= g_FogDebugParams.z;
    const bool   bVolume       = g_FogVolumeParams.x > 0.5f && bCompareRight == false;
    const float4 fog           = SceneFog::compute( input._uv, origin, direction, length( surfacePoint - origin ), bVolume );

    // 하늘(깊이 1)은 건드리지 않는다 — 블렌드가 (0, 0, 0, 0) 이면 장면 색 그대로다(하늘 보기 LUT 가 자기 공중 원근을 이미 담았다).
    const bool bSky = deviceDepth >= 1.0f;
    return bSky ? float4( 0.0f, 0.0f, 0.0f, 0.0f ) : fog;
}
