/**
 * @file DynamicResolutionController.h
 * @brief GPU 프레임 시간이 예산을 깨면 3D 렌더 배율을 한 단계씩 내리고, 여유가 오래 이어지면 한 단계씩 올리는 자동 품질 조정기입니다(게임 스레드).
 * @details 입력은 GPU 프레임 시간(`GPUFrameTimer` 의 표본)이다 — 벽시계는 vsync 에 묶여 여유가 서지 않아 내려간 배율이 돌아오지 않았다(언리얼 Dynamic Resolution 도 GPU 시간으로 판단한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Platform/Window/PlatformThermal.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUFrameTimer.h"
#include "Engine/System/Config/DynamicResolutionSettings.h"

namespace sw
{
    /**
     * @class DynamicResolutionController
     * @brief 언리얼 Dynamic Resolution · 유니티 Adaptive Performance 의 렌더 배율 쪽에 해당하는 순수 계산입니다. 렌더러 없이 테스트합니다.
     * @details 배율은 1 에서 시작해 `_stepDown` 씩 `_minScale` 까지 내려가고 `_stepUp` 씩 1 까지 올라갑니다. 단계가 바뀐 뒤에는 연속 횟수를 다시 세고,
     *          `_discardSamples` 개의 표본을 버립니다(옛 배율로 그린 프레임의 시간이다). 같은 순번의 표본은 한 번만 셉니다(표본은 몇 프레임 늦고 겹친다).
     *          사용자 설정 배율(`gv_renderScale`)은 따로 곱해지는 값이고 이 조정기는 그것을 바꾸지 않습니다.
     *          열 상태(`setThermalStatus`)가 Light 이상이면 그 단계의 `_budgetRatio` 를 예산에 곱하고 배율을 `_maxScale` 아래로 묶습니다. 열 제한이 걸린 뒤
     *          GPU 시간이 늘어 따라 내려가기 전에 먼저 내린다(유니티 Adaptive Performance 의 열 경고 단계 · 언리얼 모바일 열 상태 질의와 같은 입력).
     *          열 상한은 GPU 타임스탬프가 없는 장치에서도 걸린다(`applyTimerState`). 프레임 상한(`setFrameRateLimit`)이 있으면 예산은 `_budget` 대신 그 프레임 주기다.
     */
    class SW_API DynamicResolutionController
    {
    public:
        DynamicResolutionController();

        /** @brief 설정을 넣고 배율을 1 로 되돌립니다. 설정이 틀리면 false 이고 상태는 그대로입니다. */
        [[nodiscard]] bool configure( const DynamicResolutionSettings& config );
        /**
         * @brief 시계의 상태를 봅니다. 타임스탬프가 없는 장치(`Unsupported`)면 배율을 열 상한(열 제한이 없으면 1)에 두고 false 입니다 — GPU 시간으로 올리고 내리지 않는다(벽시계로 대신하지 않는다).
         */
        [[nodiscard]] bool applyTimerState( GPUFrameTimerState state );
        /** @brief GPU 프레임 표본을 넣고 현재 배율을 돌려줍니다. 순번 0(아직 없음) · 이미 센 순번은 세지 않습니다. 설정 전에 부르면 1 입니다. */
        float32 update( const GPUFrameSample& sample );
        /** @brief 배율을 상한(열 제한이 없으면 1)으로 되돌리고 센 횟수를 지웁니다(끌 때, 씬이 바뀔 때). 열 상태는 그대로 둡니다. */
        void reset();
        /** @brief 기기 열 상태를 넣습니다. 상한이 지금 배율보다 낮으면 바로 상한으로 내리고 표본을 버립니다. 설정 전에도 상태는 기억합니다. */
        void          setThermalStatus( ThermalStatus status );
        ThermalStatus getThermalStatus() const { return _thermalStatus; }
        /** @brief 초당 프레임 상한(`gv_frameRateLimit`)을 넣습니다. 0 이하면 상한이 없어 설정의 `_budget` 이 예산입니다. */
        void setFrameRateLimit( int32 frameRateLimit ) { _frameRateLimit = frameRateLimit; }
        /** @brief 지금 열 상태의 배율 상한입니다(Unknown · None · 설정 전이면 1). */
        float32 getMaxScale() const;
        float32 getScale() const { return _scale; }

    private:
        /** @brief 지금 열 상태의 제한입니다. Unknown · None 이면 nullptr 입니다. */
        const DynamicResolutionThermalLimit* findThermalLimit() const;

    private:
        DynamicResolutionSettings _config;
        float32                   _scale;
        uint32                    _overCount;
        uint32                    _underCount;
        /// @brief 마지막으로 센 표본의 순번입니다(0 = 아직 없음).
        uint32 _lastSerial;
        /// @brief 단계를 바꾼 뒤 아직 버릴 표본 수입니다.
        uint32        _discardCount;
        int32         _frameRateLimit; ///< 초당 프레임 상한(0 이하 = 없음)
        ThermalStatus _thermalStatus;
        uint8         _bConfigured : 1;
    };
} // namespace sw
