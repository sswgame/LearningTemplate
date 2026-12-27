#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/MatchNet/NetStrangerRoadSessionComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class StrangerRoadViewComponent
     * @brief 동행의 클라이언트 쪽입니다. 같은 오브젝트의 `NetStrangerRoadSessionComponent` 에 신호 입력을 보내고 서버가 보낸 동행을 HUD 에 적습니다.
     * @details 세션 컴포넌트는 전용 서버도 지어 입력 · HUD 를 여기(`Client/`)에 둔다. HUD 문서의 신호 안내는 `[action=…]` 이라 키를 다시 매겨도 따라간다.
     */
    REFLECT( Category = "Network", DisplayName = "Stranger Road View", Tooltip = "Client side of the stranger road: sends the ping input and shows the companion on the HUD (needs a HUD Controller)" )
    class StrangerRoadViewComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit StrangerRoadViewComponent( GameObject& owner );
        ~StrangerRoadViewComponent() override;

        void onTick( TickContext& context ) override;
        void onEndPlay() override;

    private:
        /** @brief 입력을 읽고 HUD 를 고칩니다(게임 스레드, 틱 밖). */
        void update();

    private:
        PROPERTY( Required, Category = "Input", DisplayName = "Ping Action", Tooltip = "InputMap action that pings the paired stranger" )
        hashed_string _pingAction{};

        PROPERTY( Transient )
        unique_ptr<RunHUDViewModel> _viewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다)
    };

    StrangerRoadViewComponent::StrangerRoadViewComponent( GameObject& owner )
        : Component{ owner }
        , _viewModel{}
    {
    }

    StrangerRoadViewComponent::~StrangerRoadViewComponent() = default;

    void StrangerRoadViewComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( StrangerRoadViewComponent& self )
        { self.update(); } );
    }

    void StrangerRoadViewComponent::onEndPlay()
    {
        _viewModel.reset(); // 지워지는 뷰모델은 HUD 가 스스로 뗀다
        Component::onEndPlay();
    }

    void StrangerRoadViewComponent::update()
    {
        NetStrangerRoadSessionComponent* const pSession = getOwner().getComponent<NetStrangerRoadSessionComponent>();
        if ( pSession == nullptr || pSession->isStarted() == false )
            return; // 링크가 없는 월드(혼자 들어온 무대)는 보일 동행이 없다

        const InputSubsystem* const pInput = game::findSubsystem<InputSubsystem>();
        if ( pInput != nullptr && GameInputView( pInput->getInputMap(), game::findSubsystem<IInputCaptureQuery>() ).wasActionTriggered( _pingAction ) )
            (void)pSession->ping();

        if ( _viewModel == nullptr )
            _viewModel = make_unique<RunHUDViewModel>();
        if ( IHUDViewModelBinder* const pBinder = game::findSubsystem<IHUDViewModelBinder>() )
            (void)pBinder->bindHUDViewModel( getOwner(), _viewModel.get() );

        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다.
        if ( pSession->getPaired() == 0 )
        {
            _viewModel->setLines( string{ SW_LOCKEYREF( "StrangerRoad", "Waiting" ) }, string{}, string{} );
            return;
        }
        _viewModel->setLines( SW_LOCALIZED_MESSAGE( "StrangerRoad", "Paired" ).addInteger( "mine", pSession->getMyEnergy() ).addInteger( "partner", pSession->getPartnerEnergy() ).str(),
                              SW_LOCALIZED_MESSAGE( "StrangerRoad", "Pings" ).addInteger( "count", pSession->getPingCount() ).str(), string{} );
    }
} // namespace sw

#include "StrangerRoadViewComponent.cpp.gen.inl"
