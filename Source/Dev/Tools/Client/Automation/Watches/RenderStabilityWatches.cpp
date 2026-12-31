/**
 * @file RenderStabilityWatches.cpp
 * @brief 렌더 정착의 진단 감시 값 `Render.StillFrames` · `Render.ExposureErrorEv` · `Render.PresentedFrames` · `Render.ExposureAdaptation` · `Render.GIError` 입니다.
 * @details 주 렌더러가 올린 값(`RenderConvergenceSample::publish`)을 그대로 낸다. 사진 앞 정착은 감시 값이 아니라 사진 단계가 기다리는 정착 조건이다(이 파일의
 *          `RenderTemporalAccumulation` · `RenderAutoExposure` · `RenderRealtimeGI` — 셋은 "해당 없음" 과 "아직" 을 가른다). 판정은 `RenderStabilityConditions` 다.
 *          클라이언트 개발 도구라 전용 서버에는 이 감시 값이 없다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Dev/Tools/Automation/Interface/AutomationReadiness.h"
#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Client/Automation/Watches/RenderStabilityConditions.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"

namespace sw
{
    /**
     * @class RenderStabilityThresholdSubsystem
     * @brief 렌더 정착 조건의 문턱(`Config/Dev/DevConfig.json:_scenarioRun` 의 `_mapConditionThreshold`)을 엔진 범위에서 듭니다. 게임 스레드가 시나리오 시작 때 쓰고(`configure*`) 조건이 읽는다.
     * @details 싣기 전이면 비어 있다(기본값이 없다). 실시간 GI 문턱만 렌더러의 갱신기도 읽어 런타임이 든다(`RenderConvergenceSample::readMaxGIError`).
     */
    class RenderStabilityThresholdSubsystem final : public Subsystem
    {
    public:
        optional<uint32>  _minStillFrames;     ///< TAA 조건의 문턱(`_mapConditionThreshold.RenderTemporalAccumulation`)
        optional<float32> _maxExposureErrorEv; ///< 노출 조건의 문턱(`_mapConditionThreshold.RenderAutoExposure`)
        optional<float32> _maxHistoryShare;    ///< 기록 수렴 조건의 문턱(`_mapConditionThreshold.RenderHistoryConvergence`)

        SW_SUBSYSTEM_NAME( "RenderStabilityThreshold", MemoryTag::EngineMisc );

        RenderStabilityThresholdSubsystem()
            : _minStillFrames{}
            , _maxExposureErrorEv{}
            , _maxHistoryShare{}
        {
        }

    private:
        SW_SUBSYSTEM_SLOT( RenderStabilityThresholdSubsystem, Required, HostOnly );
    };

    namespace
    {
        /** @brief 감시 값 `Render.StillFrames` 입니다. 주 시점에서 TAA 기록을 버리지 않고 카메라 · 물체가 서 있던 이어진 프레임 수입니다. */
        [[nodiscard]] bool tryGetStillFrames( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const optional<RenderConvergenceSample> sample = RenderConvergenceSample::readPublished();
            if ( sample.has_value() == false )
                return false;
            outValue = static_cast<float64>( sample->_stillFrameCount );
            return true;
        }

        /** @brief 감시 값 `Render.ExposureErrorEv` 입니다. 주 시점의 노출 적응 남은 오차 상한(EV)입니다. 자동 노출을 쓰지 않으면 0 이고, 올린 표본이 없으면 값이 없습니다. */
        [[nodiscard]] bool tryGetExposureErrorEv( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const optional<RenderConvergenceSample> sample = RenderConvergenceSample::readPublished();
            if ( sample.has_value() == false )
                return false;
            outValue = static_cast<float64>( sample->_exposureErrorEv );
            return true;
        }

        /** @brief 감시 값 `Render.PresentedFrames` 입니다. 렌더 스레드가 장치의 프레임 끝(Present 길)에 넘긴 프레임 수입니다(`RenderPresentCounter`). 활동 수도 이 값이다. */
        [[nodiscard]] bool tryGetPresentedFrames( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( RenderPresentCounter::read() );
            return true;
        }

        /**
         * @brief 감시 값 `Render.ExposureAdaptation` 입니다. 되읽은 노출의 지금 EV 와 목표 EV 의 차(절댓값, EV)입니다 — 장면 밝기가 바뀐 뒤 적응이 남은 정도. 몇 프레임 늦다.
         *        노출 기록을 버린 뒤 다시 되읽기 전에는 값이 없다(0 은 "다 적응했다" 라 재기 전의 0 이 대기를 바로 놓는다).
         */
        [[nodiscard]] bool tryGetExposureAdaptation( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const optional<RenderConvergenceSample> sample = RenderConvergenceSample::readPublished();
            if ( sample.has_value() == false || sample->_bExposureAdaptation == SW_FALSE )
                return false;
            outValue = static_cast<float64>( sample->_exposureAdaptationEv );
            return true;
        }

        /** @brief 감시 값 `Render.GIError` 입니다. 실시간 프로브 GI 기록에 남은 옛 값의 몫입니다(1 이면 막 시작했다). 실시간 볼륨을 갱신하지 않는 프레임은 값이 없습니다. */
        [[nodiscard]] bool tryGetGIError( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const optional<RenderConvergenceSample> sample = RenderConvergenceSample::readPublished();
            if ( sample.has_value() == false || sample->_bRealtimeGI == SW_FALSE )
                return false;
            outValue = static_cast<float64>( sample->_giError );
            return true;
        }

        /** @brief 문턱이 없을 때의 진행 중입니다 — 기본값으로 지나가지 않고 정지 시한에 이 까닭으로 진다. */
        constexpr const utf8* kNoThresholdWhat = "no threshold - Config/Dev/DevConfig.json:_scenarioRun _mapConditionThreshold was not loaded";

        /** @brief 올린 표본이 없을 때의 진행 중입니다 — 그린 프레임이 없으니 정착도 "해당 없음" 도 아니다. */
        constexpr const utf8* kNoSampleWhat = "no convergence sample - the main renderer has not drawn a frame yet";

        /** @brief 정착 조건의 문턱입니다. */
        [[nodiscard]] RenderStabilityThresholdSubsystem& getThresholds()
        { return engine::EngineScopeUtil::getSubsystem<RenderStabilityThresholdSubsystem>(); }

        /** @brief 문턱을 읽은 조건의 판정입니다 — 문턱이 없으면 진행 중, 있으면 올린 표본에 @p pEvaluate 를 부릅니다(조건 넷이 같은 꼴이다). */
        template <typename TThreshold>
        AutomationReadiness evaluateWithThreshold( const optional<TThreshold>& threshold, AutomationReadiness ( *pEvaluate )( const RenderConvergenceSample&, TThreshold ) )
        {
            if ( threshold.has_value() == false )
                return AutomationReadiness::waiting( 0, kNoThresholdWhat );
            const optional<RenderConvergenceSample> sample = RenderConvergenceSample::readPublished();
            return sample.has_value() ? pEvaluate( *sample, *threshold ) : AutomationReadiness::waiting( 0, kNoSampleWhat );
        }

        /** @brief 조건 `RenderTemporalAccumulation` 입니다(`RenderStabilityConditions::evaluateTemporalAccumulation`). */
        AutomationReadiness getTemporalAccumulationReadiness()
        {
            return evaluateWithThreshold( getThresholds()._minStillFrames, &RenderStabilityConditions::evaluateTemporalAccumulation );
        }

        /** @brief 조건 `RenderAutoExposure` 입니다(`RenderStabilityConditions::evaluateAutoExposure`). */
        AutomationReadiness getAutoExposureReadiness()
        {
            return evaluateWithThreshold( getThresholds()._maxExposureErrorEv, &RenderStabilityConditions::evaluateAutoExposure );
        }

        /** @brief 조건 `RenderRealtimeGI` 입니다(`RenderStabilityConditions::evaluateRealtimeGI`). 싣지 않은 문턱은 0 이다(실을 수 있는 값은 0 보다 크다). */
        AutomationReadiness getRealtimeGIReadiness()
        {
            const float32 maxError = RenderConvergenceSample::readMaxGIError();
            return evaluateWithThreshold( maxError > 0.0f ? optional<float32>{ maxError } : optional<float32>{}, &RenderStabilityConditions::evaluateRealtimeGI );
        }

        /** @brief 조건 `RenderHistoryConvergence` 입니다(`RenderStabilityConditions::evaluateHistoryConvergence` — 볼륨 구름 · 볼륨 안개의 고정 비율 기록). */
        AutomationReadiness getHistoryConvergenceReadiness()
        {
            return evaluateWithThreshold( getThresholds()._maxHistoryShare, &RenderStabilityConditions::evaluateHistoryConvergence );
        }

        /** @brief 조건 `RenderExtraViewDraw` 입니다(`RenderStabilityConditions::evaluateExtraViewDraw` — 문턱이 없다). */
        AutomationReadiness getExtraViewDrawReadiness()
        {
            const optional<RenderConvergenceSample> sample = RenderConvergenceSample::readPublished();
            return sample.has_value() ? RenderStabilityConditions::evaluateExtraViewDraw( *sample ) : AutomationReadiness::waiting( 0, kNoSampleWhat );
        }

        /** @brief `RenderHistoryConvergence` 의 문턱 — 첫 표본의 남은 몫(0 보다 크고 1 보다 작다). */
        expected<void> configureHistoryConvergence( float64 threshold )
        {
            if ( threshold <= 0.0 || threshold >= 1.0 )
                return unexpected( Error{ Error::Type::InvalidArgument, "the threshold is the share of the first sample left (between 0 and 1)", "RenderHistoryConvergence" } );
            getThresholds()._maxHistoryShare = static_cast<float32>( threshold );
            return {};
        }

        /** @brief `RenderTemporalAccumulation` 의 문턱 — 가만히 있던 프레임 수(1 이상 정수, TAA 기록 섞는 비율의 역수 몇 배). */
        expected<void> configureTemporalAccumulation( float64 threshold )
        {
            const uint32 minStillFrames = 1.0 <= threshold && threshold <= static_cast<float64>( MathUtil::kMaxInt32 ) ? static_cast<uint32>( threshold ) : 0u;
            if ( minStillFrames == 0 || static_cast<float64>( minStillFrames ) != threshold )
                return unexpected( Error{ Error::Type::InvalidArgument, "the threshold is a frame count (a whole number, 1 or more)", "RenderTemporalAccumulation" } );
            getThresholds()._minStillFrames = minStillFrames;
            return {};
        }

        /** @brief `RenderAutoExposure` 의 문턱 — 남은 노출 오차(0 이상, EV). */
        expected<void> configureAutoExposure( float64 threshold )
        {
            if ( threshold < 0.0 )
                return unexpected( Error{ Error::Type::InvalidArgument, "the threshold is an exposure error (0 or more, EV)", "RenderAutoExposure" } );
            getThresholds()._maxExposureErrorEv = static_cast<float32>( threshold );
            return {};
        }

        /** @brief `RenderRealtimeGI` 의 문턱 — 옛 기록의 남은 몫(0 보다 크고 1 보다 작다). */
        expected<void> configureRealtimeGI( float64 threshold )
        {
            if ( threshold <= 0.0 || threshold >= 1.0 )
                return unexpected( Error{ Error::Type::InvalidArgument, "the threshold is the share of the old history left (between 0 and 1)", "RenderRealtimeGI" } );
            RenderConvergenceSample::setMaxGIErrorThreshold( static_cast<float32>( threshold ) );
            return {};
        }
    } // namespace

    SW_AUTOMATION_WATCH( renderStillFrames, "Render.StillFrames", "Frames in a row the main view kept its TAA history with the camera and objects still (temporal accumulation)",
                         &tryGetStillFrames, Render );
    SW_AUTOMATION_WATCH( renderExposureErrorEv, "Render.ExposureErrorEv", "Upper bound (EV) of how far auto exposure may still be from its target on the main view (0 = fixed exposure)",
                         &tryGetExposureErrorEv, Render );
    SW_AUTOMATION_WALL_WATCH( renderPresentedFrames, "Render.PresentedFrames",
                              "Frames the render thread recorded and handed to the device's end of frame (the Present path; frames advanced without drawing do not count)",
                              &tryGetPresentedFrames, &AutomationWatchUtil::readCounterActivity<RenderPresentCounter>, Render );
    SW_AUTOMATION_WATCH( renderExposureAdaptation, "Render.ExposureAdaptation",
                         "Read-back |current EV - target EV| of auto exposure on the main view (a few frames late; 0 = adapted or fixed exposure, no value until measured after a history reset)", &tryGetExposureAdaptation, Render, AutomationWatchTrait::GameClock );
    SW_AUTOMATION_WATCH( renderGIError, "Render.GIError", "Share of the old realtime probe GI history that is still mixed in (1 = just restarted, no value without a realtime volume)", &tryGetGIError, Render );

    SW_ENGINE_SUBSYSTEM( RenderStabilityThresholdSubsystem, Shared, engine::kDefaultSubsystemFactory );

    // 사진 앞 렌더 정착 — 이력을 든 렌더러 곁에서 등록한다(실행기는 조건 이름만 안다).
    SW_STATIC_REGISTRATION( AutomationBlocker, renderTemporalAccumulation, "RenderTemporalAccumulation", &getTemporalAccumulationReadiness, AutomationBlockScope::RenderStable,
                            &configureTemporalAccumulation );
    SW_STATIC_REGISTRATION( AutomationBlocker, renderAutoExposure, "RenderAutoExposure", &getAutoExposureReadiness, AutomationBlockScope::RenderStable, &configureAutoExposure );
    SW_STATIC_REGISTRATION( AutomationBlocker, renderRealtimeGI, "RenderRealtimeGI", &getRealtimeGIReadiness, AutomationBlockScope::RenderStable, &configureRealtimeGI );
    SW_STATIC_REGISTRATION( AutomationBlocker, renderHistoryConvergence, "RenderHistoryConvergence", &getHistoryConvergenceReadiness, AutomationBlockScope::RenderStable, &configureHistoryConvergence );
    SW_STATIC_REGISTRATION( AutomationBlocker, renderExtraViewDraw, "RenderExtraViewDraw", &getExtraViewDrawReadiness, AutomationBlockScope::RenderStable );
} // namespace sw
