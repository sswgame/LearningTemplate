/**
 * @file OverdrawMeasureSubsystem.h
 * @brief 보기 모드 `Overdraw` 의 화면에서 겹친 횟수(평균 · 최대 · N 겹 넘는 화소 비율)를 재는 개발 서브시스템입니다(개발 명령 `overdraw.measure`, HUD 구역 `overdraw`).
 * @details 셰이더는 그릴 때마다 빨강에 `kViewModeOverdrawStep`(binding_output.hlsli)을 더하고 톤맵을 거치지 않는다. 화면 한 장을 PPM 으로 받아 화소마다 빨강에서 겹을 되셉니다.
 *          12 겹쯤에서 빨강이 255 에 닿아 그보다 많은 겹은 최대값으로만 보입니다. 화면에 나간 그림을 읽으므로 그 위에 그린 HUD · 콘솔 화소도 함께 셉니다.
 *          언리얼 Shader Complexity & Quad Overdraw · 유니티 Scene 뷰 Overdraw 의 수치 판입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Subsystem/Subsystem.h"

namespace sw
{
    struct AutomationImage;

    /** @struct OverdrawStatistics @brief 화면 한 장의 겹침 수치입니다. */
    struct SW_DEV_TOOLS_API OverdrawStatistics
    {
        /** @brief 한 겹이 더하는 빨강(0..255)입니다. 셰이더 `kViewModeOverdrawStep`(0.08)과 같은 값이어야 합니다. */
        static constexpr float32 kRedPerLayer  = 0.08f * 255.0f;
        static constexpr uint8   kSaturatedRed = 255;

        float64 _averageLayers{ 0.0 };
        float64 _overThresholdFraction{ 0.0 }; ///< `_threshold` 겹 넘게 그린 화소의 비율(0..1)
        uint32  _maxLayers{ 0 };
        uint32  _threshold{ 0 };
        bool    _bSaturated{ false }; ///< 빨강이 255 에 닿은 화소가 있다(실제 최대 겹은 더 많을 수 있다)

        /** @brief @p image 의 화소마다 겹을 되세어 수치를 냅니다. 빈 그림이면 모두 0 입니다. */
        static OverdrawStatistics compute( const AutomationImage& image, uint32 threshold );
    };

    /**
     * @class OverdrawMeasureSubsystem
     * @brief 화면을 맡기고(`request`) 다 쓰이면 읽어 `OverdrawStatistics` 를 듭니다. 게임 스레드에서만 부릅니다.
     */
    class SW_DEV_TOOLS_API OverdrawMeasureSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "OverdrawMeasure" );
        static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::RenderCPU;

        OverdrawMeasureSubsystem();
        ~OverdrawMeasureSubsystem() override                                   = default;
        OverdrawMeasureSubsystem( const OverdrawMeasureSubsystem& )            = delete;
        OverdrawMeasureSubsystem& operator=( const OverdrawMeasureSubsystem& ) = delete;

        SubsystemHostMask getSubsystemHost() const override;

        /** @brief 다음 프레임의 화면을 맡깁니다. 파일을 맡기지 못하면 false 입니다. */
        [[nodiscard]] bool request( uint32 threshold );
        /** @brief 맡긴 화면이 다 쓰였으면 읽어 결과를 바꿉니다. 결과를 보는 쪽이 매번 부릅니다. */
        void poll();

        bool                      isPending() const { return _pendingTicket != 0; }
        bool                      hasResult() const { return _bHasResult != SW_FALSE; }
        const OverdrawStatistics& getResult() const { return _result; }

    private:
        OverdrawStatistics _result;
        uint32             _pendingTicket;
        uint32             _pendingThreshold;
        uint8              _bHasResult : 1;
    };
} // namespace sw
