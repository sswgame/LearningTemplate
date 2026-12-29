/**
 * @file SceneAutomationSteps.cpp
 * @brief 시나리오가 씬과 연출을 다루는 단계입니다.
 * @details - `<LoadScene path="game/x/maps/a.scene.xml" timeoutFrames="600"/>`: 씬 로드를 요청하고 그 씬이 활성이 될 때까지 시나리오 시계를 붙잡는다(못 열면 실패).
 *          - 감시 값 `Scene.ActivePath`: 활성 씬이 온 에셋 경로다. `<Expect watch="Scene.ActivePath" isAsset="guid:…"/>` 로 세이브 불러오기가 찍은 씬으로 옮겼는지 본다(감사 G-7).
 *          - `<PlaySequence object="Intro"/>`: 활성 씬의 그 이름 오브젝트에 붙은 시퀀스(`SequencePlayerComponent`)를 처음부터 재생한다.
 *            재생 칸 `rate`(0 보다 큰 속도) · `direction`(Forward · Reverse = 끝에서 거꾸로) · `loop`(Once · Loop · PingPong) · `movement`(Free · Blocked · Confined) · `rangeStart` · `rangeEnd` 는 그 재생에 건다(비우면 씬 값).
 *          - `<WaitSequence object="Intro" timeoutFrames="1800"/>`: 그 시퀀스가 끝날 때까지 붙잡는다(언리얼 Sequencer 의 Play → Wait 같은 쌍).
 *          - `<SkipSequence object="Intro"/>`: 재생 중인 그 시퀀스를 끝으로 건너뛴다(언리얼 `GoToEndAndStop` — 끝 상태 적용, 정상 끝). 재생 중이 아니면 실패다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Duration.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationResult.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `LoadScene` 의 인자입니다. */
    REFLECT()
    struct AutomationLoadSceneParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        DataPath _path; ///< 씬(GUID, 작업 사본 `scratch/…` 과 없는 씬을 일부러 여는 단계는 경로 글)
        PROPERTY( Min = 1 )
        optional<uint32> _timeoutFrames{}; ///< 비우면 단계의 기본 시한(`SceneAutomationSteps.cpp`)
    };

    /**
     * @brief `PlaySequence` · `WaitSequence` · `SkipSequence` 의 인자입니다.
     * @details 재생 칸(`PlaySequence` 만 본다)은 컴포넌트의 공개 설정을 그대로 거는 것이다. 비우면 씬에 적힌 값으로 튼다. 열거 칸은 읽을 때(시작 검사) 이름을 확인한다.
     *          범위는 둘 다 0 이면 시퀀스 전체다(재생기는 시작 < 끝이 아닌 범위를 거절하므로 0..0 은 범위가 아니다).
     */
    REFLECT()
    struct AutomationSequenceStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _object{};
        PROPERTY( Min = 1 )
        optional<uint32> _timeoutFrames{}; ///< 비우면 단계의 기본 시한(`SceneAutomationSteps.cpp`)
        PROPERTY( Min = 0.0, Tooltip = "PlaySequence: play rate above 0 (0 keeps the scene's rate)" )
        float32 _rate{ 0.0f };
        PROPERTY( Tooltip = "PlaySequence: Forward plays from the start, Reverse from the end" )
        PlayDirection _direction{ PlayDirection::Forward };
        PROPERTY( Tooltip = "PlaySequence: loop mode; empty keeps the scene's mode" )
        optional<LoopMode> _loop{};
        PROPERTY( Tooltip = "PlaySequence: player movement; empty keeps the scene's policy" )
        optional<SequencePlayerMovement> _movement{};
        PROPERTY( Tooltip = "PlaySequence: first frame of the playback range (with rangeEnd; both 0 play the whole sequence)" )
        int32 _rangeStart{ 0 };
        PROPERTY( Tooltip = "PlaySequence: last frame of the playback range" )
        int32 _rangeEnd{ 0 };
    };

    namespace
    {
        struct SceneAutomationStepsInternal
        {
            static constexpr uint32 kDefaultLoadTimeoutFrames     = 600;
            static constexpr uint32 kDefaultSequenceTimeoutFrames = 3600;

            /** @brief `LoadScene` 이 요청한 씬 로드의 답입니다 — 이번 실행의 붙잡은 단계 상태라 실행기가 소유하고, 단계가 놓이거나 실행이 끝나면 지운다. */
            struct PendingLoad final : IAutomationStepState
            {

                TaskFuture<SceneHandle>   _future;
                AutomationLoadSceneParams _params; ///< 붙잡는 동안 한 번만 푼 단계 속성(대기 프레임마다 다시 풀지 않는다)
                PendingLoad( TaskFuture<SceneHandle> future, AutomationLoadSceneParams params )
                    : _future{ std::move( future ) }
                    , _params{ std::move( params ) }
                {
                }
            };

            static bool runNothing( IAutomationStepContext& /*context*/, const AutomationStep& /*step*/ )
            {
                return true; // 일은 붙잡기 함수가 했다
            }

            static AutomationStepReadiness holdLoadScene( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input )
            {
                // 상태는 맡긴 이 단계만 만든다 — 같은 타입으로 되돌려 읽는다. 속성도 그 상태에 담아 붙잡는 프레임마다 다시 풀지 않는다.
                PendingLoad* pPending = static_cast<PendingLoad*>( context.findHeldStepState( step ) );
                if ( pPending == nullptr )
                {
                    AutomationLoadSceneParams firstParams = step.readValidatedProperties<AutomationLoadSceneParams>();
                    TaskFuture<SceneHandle>   future      = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().loadSceneAsync( firstParams._path.get(), SceneLoadType::Travel );
                    if ( future.isValid() == false )
                    {
                        context.recordFailure( step, "the scene load could not be requested" );
                        return AutomationStepReadiness::Run;
                    }
                    pPending = static_cast<PendingLoad*>( &context.setHeldStepState( step, make_unique<PendingLoad>( std::move( future ), std::move( firstParams ) ) ) );
                }
                const AutomationLoadSceneParams& params   = pPending->_params; // 참조는 이 함수가 돌아올 때까지 산다(`AutomationHeldProperties::read` 와 같은 수명)
                const SceneLoadProgress          progress = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().readLoadProgress( pPending->_future );
                if ( progress == SceneLoadProgress::Failed )
                {
                    // 로드가 실패로 끝났다 — 시한까지 붙잡지 않고 시작 씬 로드(`AutomationRunner::holdForStartScene`)처럼 바로 끝낸다. 포기가 상태(pPending)를 지운다.
                    StringBuilder<constant::buffer::kMax1024> reason;
                    reason.appendFormat( "the scene '%#' failed to load (see the log)", params._path.get() );
                    context.giveUpWait( step, AutomationFailureType::LoadError, params._path.get(), reason.view() );
                    return AutomationStepReadiness::Skip;
                }
                const bool bLoaded = progress == SceneLoadProgress::Active;
                // Run 이면 실행기가 상태를 지운다 — 그 뒤로 pPending 을 읽지 않는다.
                StringBuilder<constant::buffer::kMax1024> waitingFor;
                if ( context.isWaitingForDue() ) // 대기 까닭 글은 실행기가 글을 쓸 차례에만 짓는다 — 나머지 프레임은 앞 글이 남는다
                    waitingFor.appendFormat( "the scene '%#%#", params._path.get(), pPending->_future.isReady() ? "' to become active" : "' to load" );
                const AutomationStepReadiness hold = context.waitUntilReady( step, input, bLoaded, params._timeoutFrames.value_or( kDefaultLoadTimeoutFrames ), waitingFor.view() );
                if ( hold == AutomationStepReadiness::Run && bLoaded == false )
                    context.recordFailure( step, "the scene did not become active in time" );
                return hold;
            }

            /** @brief 감시 값 `Scene.ActivePath` 입니다. 활성 씬이 온 에셋 경로이고, 활성 씬이 없으면 값이 없습니다. */
            [[nodiscard]] static bool tryGetActivePath( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const Scene* const pScene = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().getActiveScene();
                if ( pScene == nullptr )
                {
                    outValue.setText( "there is no active scene" );
                    return false;
                }
                outValue.setText( pScene->getSourcePath() );
                return true;
            }

            /** @brief 단계 속성 @p params 의 `object`(`AutomationTarget` 규칙)의 시퀀스 재생기입니다. 못 고르거나 재생기가 없으면 그 까닭입니다. 속성은 부르는 쪽이 한 번 풀어 넘긴다. */
            [[nodiscard]] static expected<SequencePlayerComponent*> findSequence( IAutomationStepContext& context, const AutomationSequenceStepParams& params )
            {
                return AutomationTarget::findComponent<SequencePlayerComponent>( context.findActiveObjectManager(), params._object );
            }

            static bool runPlaySequence( IAutomationStepContext& context, const AutomationStep& step )
            {
                const AutomationSequenceStepParams       params   = step.readValidatedProperties<AutomationSequenceStepParams>();
                const expected<SequencePlayerComponent*> sequence = findSequence( context, params );
                if ( sequence.has_value() == false )
                {
                    context.recordFailure( step, StringUtil::toString( sequence.error() ) );
                    return true;
                }
                SequencePlayerComponent* const pSequence = *sequence;
                if ( params._loop.has_value() )
                    pSequence->setLoopMode( *params._loop );
                if ( params._movement.has_value() )
                    pSequence->setPlayerMovement( *params._movement );
                if ( params._rate != 0.0f && pSequence->setPlayRate( params._rate ) == false )
                {
                    context.recordFailure( step, "the sequence player rejected the rate" );
                    return true;
                }
                // 범위는 틀기 전에 건다 — 틀기가 범위의 처음(역방향이면 끝)에서 시작한다.
                const bool bRange = params._rangeStart != 0 || params._rangeEnd != 0;
                if ( bRange && pSequence->setPlaybackRange( params._rangeStart, params._rangeEnd ) == false )
                {
                    context.recordFailure( step, "the sequence player rejected the playback range" );
                    return true;
                }
                pSequence->play( params._direction );
                return true;
            }

            static bool runSkipSequence( IAutomationStepContext& context, const AutomationStep& step )
            {
                const expected<SequencePlayerComponent*> sequence = findSequence( context, step.readValidatedProperties<AutomationSequenceStepParams>() );
                if ( sequence.has_value() == false )
                    context.recordFailure( step, StringUtil::toString( sequence.error() ) );
                else if ( ( *sequence )->skipToEnd() == false )
                    context.recordFailure( step, "the sequence was not playing" );
                return true;
            }

            static AutomationStepReadiness holdWaitSequence( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input )
            {
                // 붙잡는 프레임마다 다시 풀지 않는다(단계 상태). 참조는 이 함수가 돌아올 때까지 산다.
                const AutomationSequenceStepParams&      params   = AutomationHeldProperties<AutomationSequenceStepParams>::read( context, step );
                const expected<SequencePlayerComponent*> sequence = findSequence( context, params );
                const bool                               bDone    = sequence.has_value() == false || ( *sequence )->isPlaying() == false;
                StringBuilder<constant::buffer::kMax256> waitingFor;
                if ( context.isWaitingForDue() ) // 대기 까닭 글은 실행기가 글을 쓸 차례에만 짓는다 — 나머지 프레임은 앞 글이 남는다
                    waitingFor.appendFormat( "the sequence on '%#' to finish playing", params._object );
                const AutomationStepReadiness hold = context.waitUntilReady( step, input, bDone, params._timeoutFrames.value_or( kDefaultSequenceTimeoutFrames ), waitingFor.view() );
                if ( hold == AutomationStepReadiness::Run && sequence.has_value() == false )
                    context.recordFailure( step, StringUtil::toString( sequence.error() ) );
                else if ( hold == AutomationStepReadiness::Run && bDone == false )
                    context.recordFailure( step, "the sequence was still playing when the wait timed out" );
                return hold;
            }
        };
    } // namespace

    SW_AUTOMATION_STEP( sceneLoadScene, "LoadScene", &SceneAutomationStepsInternal::runNothing, AutomationStepSchema::of<AutomationLoadSceneParams>(), AutomationStepDesc{}.withStepReadiness( &SceneAutomationStepsInternal::holdLoadScene ).withDeclaredWait( &AutomationDeclaredWait::readFrameWait<AutomationLoadSceneParams> ), Simulation );
    SW_AUTOMATION_QUERY_WATCH( sceneActivePath, "Scene.ActivePath", "Asset path the active scene was loaded from (compare it with isAsset)", &SceneAutomationStepsInternal::tryGetActivePath, false,
                               false, Simulation );
    SW_AUTOMATION_STEP( scenePlaySequence, "PlaySequence", &SceneAutomationStepsInternal::runPlaySequence, AutomationStepSchema::of<AutomationSequenceStepParams>(), AutomationStepDesc{}.withDeclaredWait( &AutomationDeclaredWait::readFrameWait<AutomationSequenceStepParams> ), Simulation );
    SW_AUTOMATION_STEP( sceneSkipSequence, "SkipSequence", &SceneAutomationStepsInternal::runSkipSequence, AutomationStepSchema::of<AutomationSequenceStepParams>(), AutomationStepDesc{}.withDeclaredWait( &AutomationDeclaredWait::readFrameWait<AutomationSequenceStepParams> ), Simulation );
    SW_AUTOMATION_STEP( sceneWaitSequence, "WaitSequence", &SceneAutomationStepsInternal::runNothing, AutomationStepSchema::of<AutomationSequenceStepParams>(), AutomationStepDesc{}.withStepReadiness( &SceneAutomationStepsInternal::holdWaitSequence ).withDeclaredWait( &AutomationDeclaredWait::readFrameWait<AutomationSequenceStepParams> ), Simulation );
} // namespace sw

#include "SceneAutomationSteps.cpp.gen.inl"
