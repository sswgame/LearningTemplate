/**
 * instance_data.hlsli — 정점 애니메이션(VAT) 프레임 고르기(VertexAnimationMath)와 셰이더가 쓰는 가시 항목 · 인스턴스 플래그 상수. 원소 선언과 비트 담기 · 풀기는 instance_data.h 다.
 */

#ifndef SW_ENGINE_INSTANCEDATA_HLSLI
#define SW_ENGINE_INSTANCEDATA_HLSLI

#include "shared/instance/instance_data.h"

SW_SHADER_SHARED_BEGIN

/** @brief 정점 애니메이션(VAT)이 보간하는 두 프레임과 사이 비율입니다. */
struct VertexAnimationFrame
{
    uint _first  SW_SHADER_SHARED_VALUE_INIT;
    uint _second SW_SHADER_SHARED_VALUE_INIT;
    float _alpha SW_SHADER_SHARED_VALUE_INIT;
};

/** @brief VAT 프레임 고르기. 그리기(binding.hlsli `InstanceData::computeVertexAnimationElements`)와 CPU 판(에디터 피킹 `EditorViewportRayPick`)이 함께 부른다. */
struct VertexAnimationMath
{
    /**
     * @brief 시각 @p time 의 프레임입니다. @p frameCount 는 1 이상이다.
     * @details 시계와 인스턴스 오프셋은 CPU 가 같은 주기로 접어 보낸다(EngineConfig _shaderTimeRollover, 감사 C-12). 오프셋을 적은 뒤 시계가 한 번 접히면 합이 음수가 된다 —
     *          반복 클립은 감아 이어 돌고(주기마다 한 번 위상이 뛴다, Godot TIME 과 같다), 한 번 도는 클립은 접힘이 지난 시간이라 끝 프레임이다.
     */
    static VertexAnimationFrame computeFrame( float time, float frameRate, uint frameCount, bool bLoop )
    {
        const float frameTotal    = float( frameCount );
        const float framePosition = time * frameRate;
        float       wrapped       = framePosition;
        if ( bLoop )
        {
            wrapped = framePosition - float( int( framePosition / frameTotal ) ) * frameTotal; // int 는 0 쪽으로 자르므로 음수는 한 바퀴를 더한다
            wrapped = wrapped < 0.0f ? wrapped + frameTotal : wrapped;
        }
        else
        {
            const bool bPastEnd = framePosition < 0.0f || framePosition > frameTotal - 1.0f;
            wrapped             = bPastEnd ? frameTotal - 1.0f : framePosition;
        }
        const uint           lastFrame = frameCount - 1u;
        const uint           frame     = uint( wrapped );
        VertexAnimationFrame result;
        result._first  = frame < lastFrame ? frame : lastFrame;
        result._second = result._first < lastFrame ? result._first + 1u : ( bLoop ? 0u : lastFrame );
        result._alpha  = wrapped - float( result._first );
        return result;
    }
};

SW_SHADER_SHARED_END

#if !defined( __cplusplus )
/// 가시 목록 항목(컬링이 쓰고 정점 셰이더가 읽는다): 아래 24비트 인스턴스 번호, 다음 3비트 LOD 단계(머리 배치에서의 오프셋), 위쪽 5비트 LOD 크로스페이드 코드(binding.hlsli `Appearance::computeLODFadeAppearance`).
static const uint kVisibleEntryIDMask     = SW_VISIBLE_ENTRY_ID_MASK;
static const uint kVisibleEntryLevelShift = 24u;
static const uint kVisibleEntryLevelMask  = 7u;
static const uint kVisibleEntryFadeShift  = 27u;
/// 인스턴스 플래그(`InstanceData::_instanceFlags`, 값은 binding_slots.h 12 절). 빈 칸은 컬링(gpu_cull.hlsl)이 빼서 그리지 않고, GPU 메시 입자의 죽은 칸(vfx_mesh_instance.hlsl)이 켠다.
/// 패스 · 조명 채널 · 레이어 비트는 C++ 가 올리고(PrimitiveRenderFlags 의 그림자 · 메인 패스 · 캡처 · 조명 채널 · 렌더 레이어) 컬링이 행의 비트와 견준다.
static const uint kInstanceFlagEmpty    = SW_INSTANCE_FLAG_EMPTY;
static const uint kInstanceFlagMainPass = SW_INSTANCE_FLAG_MAIN_PASS;
static const uint kInstanceFlagShadow   = SW_INSTANCE_FLAG_SHADOW;
static const uint kInstanceFlagCapture  = SW_INSTANCE_FLAG_CAPTURE;
static const uint kInstanceFlagDefault  = SW_INSTANCE_FLAG_DEFAULT;
#endif // !__cplusplus

#endif // SW_ENGINE_INSTANCEDATA_HLSLI
