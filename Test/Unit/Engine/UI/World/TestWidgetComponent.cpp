// WidgetComponentTest — World 위젯 컴포넌트의 콘텐츠 바꾸기. 화면 스택 · 디바이스 없음(nogpu).
#include "pch.h"

#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Render/UIPaintPass.h"
#include "Engine/UI/WidgetTree/UIPointerState.h"
#include "Engine/UI/WidgetTree/UIReply.h"
#include "Engine/UI/World/UIWidgetComponentSubsystem.h"
#include "Engine/UI/World/WidgetComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/UI/WidgetTree/UITestLeaf.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestWidgetComponent )

using namespace sw;

namespace
{
    /** @struct WidgetComponentTestAccess @brief `WidgetComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WidgetComponentTestAccess
    {
        static constexpr const utf8* kLinkWidgetSubsystem = "linkWidgetSubsystem";
        static constexpr const utf8* kAcceptsInput        = "_bAcceptsInput";

        static void linkWidgetSubsystem( WidgetComponent& self, UIWidgetComponentSubsystem* pService ) { test::ReflectedMethod<void( UIWidgetComponentSubsystem* )>::call( self, kLinkWidgetSubsystem, pService ); }
        static void setAcceptsInput( WidgetComponent& self, bool bAcceptsInput ) { test::ReflectedFieldRead::write( self, kAcceptsInput, bAcceptsInput ); }
    };

    /** @brief `UIContentClearLeaf` 가 지워진 때입니다. */
    struct ContentClearLog
    {
        bool _bDestroyed{ false };
        bool _bDestroyedInHandler{ false }; ///< 처리기가 도는 동안 지워졌다
    };

    /** @brief 눌리면 자기가 든 컴포넌트의 콘텐츠를 비우고 포인터를 잡는 위젯입니다. */
    class UIContentClearLeaf final : public Widget
    {
    public:
        UIContentClearLeaf( WidgetComponent& component, ContentClearLog& log )
            : Widget{}
            , _pComponent{ &component }
            , _pLog{ &log }
        {
        }
        ~UIContentClearLeaf() override { _pLog->_bDestroyed = true; }

        UIReply onPointerEvent( const UIPointerEvent& event, UIRoutePhase /*phase*/ ) override
        {
            if ( event._type != UIPointerEventType::Down )
                return UIReply::makeUnhandled();
            ContentClearLog* const pLog = _pLog; // 지워졌으면 멤버를 읽을 수 없다
            _pComponent->setContent( nullptr );
            pLog->_bDestroyedInHandler = pLog->_bDestroyed;
            UIReply reply              = UIReply::makeHandled();
            reply.capturePointer();
            return reply;
        }

    private:
        WidgetComponent* _pComponent;
        ContentClearLog* _pLog;
    };
} // namespace

/**
 * @brief [WidgetComponentTest] World 위젯의 이벤트 처리기가 자기 콘텐츠를 비워도 위젯은 전달이 끝난 뒤 지워지고, 비운 컴포넌트는 포인터를 잡지 않으며, 새 콘텐츠를 다시 받는다
 * @details 변이: 콘텐츠를 비울 때 트리째 지우면 전달 중인 트리가 사라져 처리기 안에서 지워진다.
 */
SW_TEST_CASE( WidgetComponentTest, WorldContentClearedInsideItsHandler )
{
    UIWidgetComponentSubsystem service; // 컴포넌트가 등록하므로 관리자보다 오래 산다
    GameObjectManager          manager;
    WidgetComponent*           pPanel = manager.createGameObject( hashed_string( "Panel" ) )->addComponent<WidgetComponent>();
    SW_REQUIRE_NOT_NULL( pPanel );
    pPanel->setSpace( WidgetSpace::World );
    WidgetComponentTestAccess::setAcceptsInput( *pPanel, true );
    WidgetComponentTestAccess::linkWidgetSubsystem( *pPanel, &service );
    SW_EXPECT_FALSE( pPanel->canAcceptWorldInput() ); // 아직 콘텐츠가 없다

    ContentClearLog                log{};
    unique_ptr<CanvasPanel>        root = make_unique<CanvasPanel>();
    unique_ptr<UIContentClearLeaf> leaf = make_unique<UIContentClearLeaf>( *pPanel, log );
    leaf->setLayoutSlot( UITestUtil::makeCanvasSlot( 0.0f, 0.0f, 50.0f, 50.0f ) );
    root->addChild( std::move( leaf ) );
    pPanel->setContent( std::move( root ) );
    SW_EXPECT_TRUE( pPanel->canAcceptWorldInput() );

    UIPaintScratch scratch{};
    UIPaintContext paint{};
    paint._pScratch = &scratch;
    pPanel->updateWorldCanvas( paint );
    vector<CanvasTargetDrawList> listTarget;
    pPanel->appendWorldCanvas( listTarget );
    SW_EXPECT_EQUAL( size_t{ 1 }, listTarget.size() );

    UIPointerEvent down{};
    down._type                   = UIPointerEventType::Down;
    down._position               = float2{ 10.0f, 10.0f };
    const UIPointerResult result = pPanel->dispatchWorldPointer( down );
    SW_EXPECT_TRUE( result._bHandled == SW_TRUE );
    SW_EXPECT_FALSE( log._bDestroyedInHandler );
    SW_EXPECT_TRUE( log._bDestroyed );
    SW_EXPECT_NULL( pPanel->getContent() );
    SW_EXPECT_FALSE( pPanel->isWorldPointerCaptured() );
    SW_EXPECT_FALSE( pPanel->canAcceptWorldInput() );
    listTarget.clear();
    pPanel->appendWorldCanvas( listTarget );
    SW_EXPECT_TRUE( listTarget.empty() );

    pPanel->setContent( make_unique<CanvasPanel>() );
    SW_EXPECT_TRUE( pPanel->canAcceptWorldInput() );
    SW_EXPECT_FALSE( pPanel->isWorldPointerCaptured() );
    WidgetComponentTestAccess::linkWidgetSubsystem( *pPanel, nullptr );
    SW_EXPECT_NULL( pPanel->getContent() );
}

SW_TEST_FILE_END()
