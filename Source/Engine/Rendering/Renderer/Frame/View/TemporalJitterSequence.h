/**
 * @file TemporalJitterSequence.h
 * @brief TAA 의 서브픽셀 지터(`TemporalJitterSequence`)입니다 — 프레임마다 Halton(2, 3) 표본 하나만큼 투영을 옮겨, 시간 누적이 픽셀 안의 여러 자리를 모으게 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/EngineMinimal.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class TemporalJitterSequence
     * @brief 렌더러 하나의 지터 위상(프레임 번호와 바퀴의 원점)과 표본을 뷰-투영에 싣는 계산입니다. 언리얼 TAA · 유니티 URP/HDRP TAA · Godot TAA 와 같은 Halton(2, 3) 8 표본입니다.
     * @details 위상은 렌더러에 하나만 두고(`FrameRenderState::_temporalJitter`) 모든 뷰가 이번 프레임 번호를 자기 바퀴 길이로 나눈 나머지를 쓴다. 뷰마다 세면 늦게 생긴 뷰
     *          (에디터 게임 뷰 같은 추가 뷰)의 위상이 주 시점과 어긋나 사진 앞 정착이 모든 뷰의 바퀴 처음을 함께 볼 수 없다. 언리얼은 ViewState 마다 TemporalAASampleIndex 를 세지만
     *          그 정착(사진)은 주 시점 하나만 기다린다. 여기서는 여러 뷰를 함께 기다리므로 유니티 HDRP(프레임 번호 하나에서 뷰마다 나머지)처럼 한 곳에서 센다.
     *          지터는 래스터(`g_ViewProj` · `g_InvViewProj`)에만 싣는다. 컬링 · 지난 뷰-투영 · 그림자는 지터 없는 행렬을 받고(`FrameRecorder::applyViewProjection`),
     *          화면 속도는 이번 지터(`g_TemporalJitter`)를 빼서 물체 · 카메라 움직임만 남긴다(material_shader_main.hlsli · binding.hlsli `computeCameraPreviousUV`).
     *          shortcut: 프레임 번호가 2^32 에서 돌면 2 의 거듭제곱이 아닌 바퀴(업스케일 15 표본 등)는 한 번 끊긴다. 60 fps 로 2 년이라 그대로 둔다.
     */
    REFLECT( DevReflect )
    class SW_API TemporalJitterSequence
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 업스케일 없는 한 바퀴의 표본 수입니다(언리얼 `r.TemporalAASamples` 기본 8 과 같다). */
        static constexpr uint32 kSampleCount = 8;
        /** @brief 시간 업스케일에서 한 바퀴 표본 수의 상한입니다 — 배율이 작을수록 출력 픽셀마다 덮을 렌더 표본 자리가 많아진다(언리얼 TAAU 의 8 × (출력 / 렌더)², 상한 64). */
        static constexpr uint32 kMaxSampleCount = 64;

        TemporalJitterSequence();

        /** @brief 렌더러가 그리는 프레임마다 처음에 한 번 부릅니다(`FrameRenderer` 의 렌더러 시계와 같은 자리). */
        void advanceFrame() { ++_frame; }
        /**
         * @brief 이번 프레임에서 뷰가 쓸 표본 번호입니다. @p phaseCount 는 그 뷰의 한 바퀴 표본 수(`computePhaseCount`)이고 0 이면 `kSampleCount` 로 본다.
         * @details 모든 뷰가 같은 프레임 번호를 나누므로 바퀴 길이가 같은 뷰끼리는 언제 생겼든 번호가 같다.
         */
        uint32 getSampleIndex( uint32 phaseCount ) const { return ( _frame - _originFrame ) % resolveCycle( phaseCount ); }
        /** @brief 다음 프레임에서 뷰가 쓸 표본 번호입니다. 0 이면 바퀴의 처음이다. 사진 앞 정착이 모든 뷰에서 이 값이 0 일 때만 놓는다(`RenderConvergenceSample::evaluateTemporalAccumulation`). */
        uint32 getNextSampleIndex( uint32 phaseCount ) const { return ( _frame + 1u - _originFrame ) % resolveCycle( phaseCount ); }
        /** @brief 표본 @p sampleIndex 의 오프셋을 렌더 크기 @p width × @p height 의 NDC 오프셋으로 돌려줍니다. 크기가 0 이면 지터가 없습니다. */
        [[nodiscard]] static float2 computeNdcOffset( uint32 sampleIndex, uint32 width, uint32 height );
        /**
         * @brief 렌더 / 출력 배율 @p renderScale 의 한 바퀴 표본 수입니다 — 8 / 배율²(올림)을 `kSampleCount` .. `kMaxSampleCount` 로 자른다. 배율 1(업스케일 없음)이면 8 이다.
         * @details 출력 픽셀 하나가 렌더 픽셀 1 / 배율² 개를 덮는다 — 같은 바퀴 안에서 출력 픽셀마다 표본이 8 개쯤 떨어지게 늘린다(언리얼 TAAU · FSR 2 의 위상 수).
         */
        [[nodiscard]] static uint32 computePhaseCount( float32 renderScale );
        /**
         * @brief 다음 프레임을 바퀴의 처음(표본 0)으로 둡니다. 주 시점이 기록을 버린 프레임(처음 · 컷)마다 부른다. 앞 씬이 흘린 프레임 수가 다음 씬의 지터 위상을 정하지 않게 한다
         *        (언리얼은 카메라 컷에서 TAA 표본 번호를 0 으로). 추가 뷰는 원점을 옮기지 않고 주 시점의 위상을 따른다.
         */
        void restart() { _originFrame = _frame + 1u; }
        /**
         * @brief 표본 @p sampleIndex 에서 디더 문턱을 옮길 값(0 ~ 1)입니다. Halton(2) 의 sampleIndex 번째라 첫 표본은 0 이고, 8 표본이 1/8 칸을 고르게 덮는다.
         * @details 셰이더가 `g_TemporalJitter.z` 로 받아 Bayer 문턱에 더한다(binding.hlsli `Appearance::clipDither`). 누적이 프레임마다 다른 픽셀을 섞어 디더가 반투명처럼 보인다(언리얼 DitherTemporalAA).
         */
        [[nodiscard]] static float32 getDitherOffset( uint32 sampleIndex );
        /**
         * @brief 기록 첨부 패스(볼륨 구름 · 볼륨 안개)의 시간 표본 `g_TemporalSample.xyz` 입니다. xy 는 텍셀 안 자리(Halton 8 표본), z 는 광선 걸음 시작(황금비 수열의 소수부)이다.
         * @details @p sampleIndex 는 그 뷰의 지터 표본 번호(`getSampleIndex`)를 그대로 받는다. 기록마다 따로 세면 늦게 생긴 뷰의 위상이 주 시점과 어긋나고,
         *          사진 앞 정착이 기다리는 바퀴 처음과도 맞지 않는다(언리얼은 `View.StateFrameIndex` 하나를 TAA · 볼륨 구름이 함께 쓴다).
         */
        [[nodiscard]] static float3 computeHistorySample( uint32 sampleIndex );
        /**
         * @brief 뷰-투영 @p viewProj 에 NDC 오프셋 @p ndcOffset 을 싣습니다(클립 xy 에 오프셋 × 클립 w 를 더한다 — 원근 · 직교 모두 화면에서 같은 거리만큼 옮겨진다).
         * @details 행벡터 규약(`mul( v, M )`)이라 클립 x · y 는 M 의 0 · 1 열과의 내적, w 는 3 열과의 내적이다.
         */
        [[nodiscard]] static float4x4 applyToViewProjection( const float4x4& viewProj, const float2& ndcOffset );

    private:
        /** @brief 표본 @p sampleIndex(0 부터 — 바퀴는 부르는 쪽이 돈다)의 픽셀 오프셋입니다. 각 성분은 -0.5 .. 0.5 입니다(Halton(2, 3) 의 sampleIndex + 1 번째). */
        [[nodiscard]] FUNCTION( TestCallable )
        static float2 getPixelOffset( uint32 sampleIndex );

    private:
        static uint32 resolveCycle( uint32 phaseCount ) { return phaseCount > 0u ? phaseCount : kSampleCount; }

        uint32 _frame;       ///< 렌더러가 그린 프레임 수(`advanceFrame`)
        uint32 _originFrame; ///< 표본 0 을 쓰는 프레임 번호(`restart`)
    };
} // namespace sw
