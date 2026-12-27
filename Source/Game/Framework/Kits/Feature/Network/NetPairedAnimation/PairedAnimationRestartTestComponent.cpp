#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class PairedAnimationRestartTestComponent
     * @brief 파일 머리말 참고.
     */
    REFLECT( Category = "Network", DisplayName = "Paired Animation Net Starter", Tooltip = "Server side: restarts this object's paired animation session each time it ends (verification scene driver)" )
    class PairedAnimationRestartTestComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit PairedAnimationRestartTestComponent( GameObject& owner );
        ~PairedAnimationRestartTestComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    private:
        /** @brief 같은 오브젝트의 `PairedAnimationComponent` 로 세션을 시작합니다(틱 뒤에 불립니다). */
        void startSession();

    private:
        PROPERTY( Category = "Network", DisplayName = "Restart Delay", Min = 0.0, Tooltip = "Seconds the session may stay ended before the next one starts", Units = s )
        Duration _restartDelay;

        PROPERTY( Transient )
        float32 _endedElapsed; ///< 세션이 재생 중이 아니었던 시간
        PROPERTY( Transient )
        uint8 _bStarts; ///< 이 프로세스가 시작한다(클라이언트가 아니고 데이터 결함으로 멈추지 않았다)
    };

    PairedAnimationRestartTestComponent::PairedAnimationRestartTestComponent( GameObject& owner )
        : Component{ owner }
        , _restartDelay{ Duration::zero() }
        , _endedElapsed{ 0.0f }
        , _bStarts{ SW_FALSE }
    {
    }

    void PairedAnimationRestartTestComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _endedElapsed = 0.0f;

        const SceneNetContext* pLink   = SceneNetContextSubsystem::findBoundFor( *this ); // 이 컴포넌트의 월드의 넷 링크(전역 세션을 찾지 않는다)
        const bool             bClient = pLink != nullptr && pLink->_role == NetPeerRole::Client;
        if ( bClient )
        {
            _bStarts = SW_FALSE; // 클라이언트는 서버가 보낸 세션을 받기만 한다
            return;
        }
        if ( getOwner().getComponent<PairedAnimationComponent>() == nullptr )
        {
            SW_LOG_ERROR_ID( "PairedAnimationRestartTestComponent.PairedAnimationNetStarter", "'%#': the paired animation net starter needs a PairedAnimationComponent on its object", getOwnerName().c_str() );
            _bStarts = SW_FALSE;
            return;
        }
        _bStarts = SW_TRUE;
    }

    void PairedAnimationRestartTestComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PairedAnimationComponent* pPaired = _bStarts == SW_TRUE ? getOwner().getComponent<PairedAnimationComponent>() : nullptr;
        if ( pPaired == nullptr )
            return;
        if ( pPaired->getSessionState() == PairedAnimationSessionState::Playing )
        {
            _endedElapsed = 0.0f;
            return;
        }
        _endedElapsed += context.getDeltaTime().count();
        if ( _endedElapsed < _restartDelay.toSecondsFloat32() )
            return;
        // 세션은 다른 오브젝트의 애니메이터를 바꾼다 — 틱 뒤에 시작한다.
        context.deferPostTickOnComponent( *this, []( PairedAnimationRestartTestComponent& component, GameObjectManager& /*manager*/ )
        {
            component.startSession();
        } );
    }

    void PairedAnimationRestartTestComponent::startSession()
    {
        PairedAnimationComponent* pPaired = getOwner().getComponent<PairedAnimationComponent>();
        if ( pPaired == nullptr )
            return;
        const PairedAnimationStartResult result = pPaired->startSession( {} );
        if ( result == PairedAnimationStartResult::Started )
        {
            _endedElapsed = 0.0f;
            return;
        }
        if ( result == PairedAnimationStartResult::ParticipantNotReady )
            return; // 클립을 읽는 중 — 다음 틱에 다시 시도한다
        SW_LOG_ERROR_ID( "PairedAnimationRestartTestComponent.PairedAnimationDidNot", "'%#': paired animation '%#' did not start (result %#); the net starter stops", getOwnerName().c_str(), pPaired->getPairedAnimationPath().c_str(), static_cast<uint32>( result ) );
        _bStarts = SW_FALSE;
    }
} // namespace sw

#include "PairedAnimationRestartTestComponent.cpp.gen.inl"
