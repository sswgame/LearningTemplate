// DialogueScreensTest — 선택 화면을 못 열면 러너가 고를 화면이 없다고 답하고, 선택 화면 · 추리 메뉴에서 고른 줄은 리플레이에 기록돼 화면 없이 다시 골라진다(nogpu).
#define SW_TEST_INTERNAL // 메모리 화면 문서를 엔진 서비스(`UIDocumentCacheSubsystem`)에 직접 올린다
#include "pch.h"

#include "Core/Serialization/BitWriter.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Dialogue/CaseViewComponent.h"
#include "Game/Framework/Client/Dialogue/DialogueChoicePanelComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/GameCommandCall.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRecord.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/UI/Document/UIDocumentCacheSubsystemTestAccess.h"
#include "Unit/Engine/UI/UISubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Character/Control/ControlSystemTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestDialogueScreens )

using namespace sw;

namespace
{
    /** @struct CaseViewComponentTestAccess @brief `CaseViewComponent` 의 비공개 값을 테스트에 엽니다. */
    struct CaseViewComponentTestAccess
    {
        static constexpr const utf8* kPopulateRecordRows = "populateRecordRows";
        static constexpr const utf8* kPopulateActionRows = "populateActionRows";
        static constexpr const utf8* kPageField = "_page";

        static uint32 countRows( const CaseViewComponent& self )
        {
            vector<PanelRow>         listRow;
            DialogueRunnerComponent* pRunner = self.getOwner().getComponent<DialogueRunnerComponent>();
            if ( pRunner == nullptr )
                return 0;
            if ( getPage( self ) == CaseViewPage::Actions )
                test::ReflectedMethod<void( const DialogueRunnerComponent &, vector<PanelRow> & )>::call( self, kPopulateActionRows, *pRunner, listRow );
            else if ( getPage( self ) == CaseViewPage::Record )
                test::ReflectedMethod<void( const DialogueRunnerComponent &, vector<PanelRow> & )>::call( self, kPopulateRecordRows, *pRunner, listRow );
            else
                return static_cast<uint32>( pRunner->getRecord().getBacklog().size() ) + 1;
            return static_cast<uint32>( listRow.size() );
        }
        static CaseViewPage getPage( const CaseViewComponent& self ) { return test::ReflectedFieldRead::readReference<CaseViewPage>( self, kPageField ); }
    };

    struct DialogueScreensTestInternal
    {
        static constexpr const utf8* kPanelPath       = "test/ui/dialogue_choice.ui.xml";
        static constexpr const utf8* kBrokenPanelPath = "test/ui/dialogue_choice_without_rows.ui.xml";
        static constexpr uint32      kStayNode        = 4;

        /** @brief Start → 선택(노드 2) → 첫 줄은 끝, 둘째 줄은 대사(노드 4)인 대화입니다. */
        static DialogueGraphAsset makeQuestion()
        {
            DialogueGraphAsset graph{};
            DialogueAssetNode  start{};
            start._id   = 1;
            start._type = DialogueAssetNodeType::Start;
            DialogueAssetNode ask{};
            ask._id         = 2;
            ask._type       = DialogueAssetNodeType::Choice;
            ask._text       = "Where?";
            ask._listChoice = { "Leave", "Stay" };
            DialogueAssetNode end{};
            end._id   = 3;
            end._type = DialogueAssetNodeType::End;
            DialogueAssetNode stay{};
            stay._id        = kStayNode;
            stay._type      = DialogueAssetNodeType::Dialogue;
            stay._text      = "Then stay";
            graph._listNode = { start, ask, end, stay };
            graph._listLink.push_back( DialogueAssetLink{ 1, DialogueGraphAsset::encodePin( 1, DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodeInputPin( 2 ) } );
            graph._listLink.push_back( DialogueAssetLink{ 2, DialogueGraphAsset::encodeChoicePin( 2, 0 ), DialogueGraphAsset::encodeInputPin( 3 ) } );
            graph._listLink.push_back( DialogueAssetLink{ 3, DialogueGraphAsset::encodeChoicePin( 2, 1 ), DialogueGraphAsset::encodeInputPin( kStayNode ) } );
            return graph;
        }

        /** @brief 선택을 묻는 러너와 화면 컴포넌트 @p TView 를 단 주민, 조종 시스템을 붙들어 두는 폰이 있는 월드입니다. */
        template <typename TView>
        struct World
        {
            GameObjectManager        _manager;
            DialogueRunnerComponent* _pRunner{ nullptr };
            TView*                   _pView{ nullptr };

            [[nodiscard]] bool populate()
            {
                GameObject* pHero  = _manager.createGameObject( hashed_string( "Hero" ) );
                GameObject* pGuide = _manager.createGameObject( hashed_string( "Guide" ) );
                if ( pHero == nullptr || pGuide == nullptr )
                    return false;
                (void)pHero->addComponent<PawnComponent>();
                _pRunner = pGuide->addComponent<DialogueRunnerComponent>();
                _pView   = pGuide->addComponent<TView>();
                if ( _pRunner == nullptr || _pView == nullptr )
                    return false;
                _pRunner->setGraph( makeQuestion() );
                return true;
            }

            void update() { _manager.update( GameSeconds{ 1.0f / 60.0f } ); }
        };

        /** @brief 한 틱을 돌려 그 틱에 실린 명령을 받아, 같은 대화를 연 새 월드 @p replay 에 다시 냅니다. 실린 명령이 없으면 false 입니다. */
        template <typename TView>
        [[nodiscard]] static bool replayInto( World<TView>& live, World<TView>& replay )
        {
            ControlSystem& control = ControlSystem::getOrCreate( live._manager );
            live.update();
            ControlSystemTestAccess::setRecording( control, false );
            const optional<int32> track = ControlSystemTestAccess::getHistory( control ).findTrack( ControlIntentTrackType::Command, hashed_string( ControlIntentHistory::kCommandTrackName ) );
            vector<ControlIntent> listTick;
            if ( track.has_value() == false || ControlSystemTestAccess::getHistory( control ).copyTrack( *track, listTick ) == false )
                return false;
            for ( const ControlIntent& tick : listTick )
            {
                ControlSystem::replayCommands( replay._manager, tick._listCommandByte, 0 );
            }
            return true;
        }

        /** @brief 오브젝트 @p targetName 에게 간 내용 없는 명령 하나의 트랙 바이트입니다(깨진 기록). */
        static vector<uint8> makeEmptyCommand( string_view targetName )
        {
            BitWriter entry;
            entry.writeBlob( reinterpret_cast<const uint8*>( targetName.data() ), static_cast<int32>( targetName.size() ) );
            entry.writeBlob( nullptr, 0 );
            return entry.releaseBytes();
        }

        /** @brief 오브젝트 @p targetName 에게 간 추리 메뉴 명령(함수 이름 @p command · 빈 id · 인자 @p argument) 하나의 트랙 바이트입니다. */
        static vector<uint8> makeCaseCommand( string_view targetName, string_view command, int32 argument )
        {
            BitWriter body;
            if ( GameCommandCall::write( body, command, string_view{}, argument ) == false )
                return {};
            const vector<uint8> bodyBytes = body.releaseBytes();
            BitWriter           entry;
            entry.writeBlob( reinterpret_cast<const uint8*>( targetName.data() ), static_cast<int32>( targetName.size() ) );
            entry.writeBlob( bodyBytes.data(), static_cast<int32>( bodyBytes.size() ) );
            return entry.releaseBytes();
        }

        [[nodiscard]] static bool assignPanel( DialogueChoicePanelComponent& panel, const utf8* pPath )
        {
            return test::ReflectedFieldRead::edit<AssetRef<UIDocumentAsset>>( panel, "_panelDocument" ).assign( pPath );
        }
    };
} // namespace

/** @brief [DialogueScreensTest] 화면 문서를 못 열면 선택지 구독을 놓아 러너가 고를 화면이 없다고 답한다(판이 대화를 닫을 수 있다). UI 가 아직 없는 동안에는 놓지 않는다 */
SW_TEST_CASE( DialogueScreensTest, PanelThatCannotOpenStopsBeingAChoiceView )
{
    using Internal = DialogueScreensTestInternal;
    SW_EXPECT_LOG( "UIScreen.DocumentNeedsListView" );
    UIDocumentCacheSubsystemTestAccess::registerMemoryDocument( engine::EngineScopeUtil::getSubsystem<UIDocumentCacheSubsystem>(), Internal::kBrokenPanelPath, R"(<UIDocument _schemaVersion="0"><BoxPanel _name="Root"/></UIDocument>)" );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        UISubsystem         uiSystem;
        SubsystemCollection scope;
        SW_REQUIRE_TRUE( scope.registerBorrowed( &uiSystem ) );
        const game::ScopedGameScope                   scoped{ scope };
        Internal::World<DialogueChoicePanelComponent> world;
        SW_REQUIRE_TRUE( world.populate() );
        SW_REQUIRE_TRUE( Internal::assignPanel( *world._pView, Internal::kBrokenPanelPath ) );
        world._manager.beginPlay();
        SW_REQUIRE_TRUE( world._pRunner->startDialogue() );
        world.update();
        SW_REQUIRE_TRUE( world._pRunner->getState() == DialogueRunnerState::WaitingForChoice );
        SW_EXPECT_TRUE( world._pRunner->hasChoiceView() ); // UI 가 아직 서지 않았다

        SW_REQUIRE_TRUE( UISubsystemTestAccess::initialize( uiSystem, input, nullptr, AssetID{} ) );
        world.update();
        SW_EXPECT_FALSE( world._pRunner->hasChoiceView() );
        SW_EXPECT_FALSE( world._pView->pickChoice( 1 ) );
        SW_EXPECT_TRUE( world._pRunner->getState() == DialogueRunnerState::WaitingForChoice );
        world._manager.endPlay();
        UISubsystemTestAccess::shutdown( uiSystem );
    }
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [DialogueScreensTest] 선택 화면에서 고른 줄은 명령 트랙에 실리고, 재생은 화면 없는 월드에서도 같은 줄을 고른다. 읽지 못한 명령은 알리고 건너뛴다 */
SW_TEST_CASE( DialogueScreensTest, PickedChoiceIsRecordedAndReplayedWithoutAScreen )
{
    using Internal = DialogueScreensTestInternal;
    SW_EXPECT_LOG( "DialogueChoicePanel.RecordedCommandBroken" );
    UIDocumentCacheSubsystemTestAccess::registerMemoryDocument( engine::EngineScopeUtil::getSubsystem<UIDocumentCacheSubsystem>(), Internal::kPanelPath, R"(<UIDocument _schemaVersion="0"><ListViewWidget _name="Rows" _rowHeight="36"/></UIDocument>)" );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        UISubsystem uiSystem;
        SW_REQUIRE_TRUE( UISubsystemTestAccess::initialize( uiSystem, input, nullptr, AssetID{} ) );
        SubsystemCollection scope;
        SW_REQUIRE_TRUE( scope.registerBorrowed( &uiSystem ) );
        const game::ScopedGameScope                   scoped{ scope };
        Internal::World<DialogueChoicePanelComponent> live;
        SW_REQUIRE_TRUE( live.populate() );
        SW_REQUIRE_TRUE( Internal::assignPanel( *live._pView, Internal::kPanelPath ) );
        live._manager.beginPlay();
        ControlSystem& control = ControlSystem::getOrCreate( live._manager );
        ControlSystemTestAccess::setRecording( control, true, 16 );
        SW_EXPECT_FALSE( live._pView->pickChoice( 1 ) ); // 화면이 열리기 전이다
        SW_EXPECT_EQUAL( 0u, control.getPendingCommandByteCount() );
        SW_REQUIRE_TRUE( live._pRunner->startDialogue() );
        SW_REQUIRE_TRUE( live._pView->pickChoice( 1 ) );
        SW_EXPECT_EQUAL( Internal::kStayNode, live._pRunner->getCurrentNodeID() );
        SW_EXPECT_TRUE( control.getPendingCommandByteCount() > 0u );

        Internal::World<DialogueChoicePanelComponent> replay;
        SW_REQUIRE_TRUE( replay.populate() ); // 플레이를 시작하지 않아 화면도 구독도 없다
        SW_REQUIRE_TRUE( replay._pRunner->startDialogue() );
        ControlSystem::replayCommands( replay._manager, Internal::makeEmptyCommand( "Guide" ), 0 );
        SW_EXPECT_TRUE( replay._pRunner->getState() == DialogueRunnerState::WaitingForChoice );
        SW_REQUIRE_TRUE( Internal::replayInto( live, replay ) );
        SW_EXPECT_EQUAL( Internal::kStayNode, replay._pRunner->getCurrentNodeID() );
        live._manager.endPlay();
        UISubsystemTestAccess::shutdown( uiSystem );
    }
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [DialogueScreensTest] 추리 메뉴의 줄 고르기와 쪽 바꾸기도 명령 트랙에 실려 재생에서 같은 대화 · 쪽이 된다. 모르는 쪽 이름과 글자 줄은 false 다 */
SW_TEST_CASE( DialogueScreensTest, CaseMenuRowsAreRecordedAndReplayed )
{
    using Internal = DialogueScreensTestInternal;
    Internal::World<CaseViewComponent> live;
    SW_REQUIRE_TRUE( live.populate() );
    live._manager.beginPlay();
    ControlSystem& control = ControlSystem::getOrCreate( live._manager );
    ControlSystemTestAccess::setRecording( control, true, 16 );
    SW_REQUIRE_TRUE( live._pRunner->startDialogue() );
    SW_REQUIRE_EQUAL( 4u, CaseViewComponentTestAccess::countRows( *live._pView ) ); // 법정 기록 · 지난 대화 · 선택지 둘
    SW_EXPECT_FALSE( live._pView->pickRow( 4 ) );
    SW_EXPECT_EQUAL( 0u, control.getPendingCommandByteCount() );
    SW_REQUIRE_TRUE( live._pView->pickRow( 3 ) );
    SW_EXPECT_EQUAL( Internal::kStayNode, live._pRunner->getCurrentNodeID() );
    SW_REQUIRE_TRUE( live._pView->showPage( "Log" ) );
    SW_EXPECT_FALSE( live._pView->pickRow( 1 ) ); // 지난 대화의 글자 줄
    SW_EXPECT_FALSE( live._pView->showPage( "Nope" ) );
    SW_EXPECT_TRUE( CaseViewComponentTestAccess::getPage( *live._pView ) == CaseViewPage::Log );

    Internal::World<CaseViewComponent> replay;
    SW_REQUIRE_TRUE( replay.populate() );
    SW_REQUIRE_TRUE( replay._pRunner->startDialogue() );
    SW_REQUIRE_TRUE( Internal::replayInto( live, replay ) );
    SW_EXPECT_EQUAL( Internal::kStayNode, replay._pRunner->getCurrentNodeID() );
    SW_EXPECT_TRUE( CaseViewComponentTestAccess::getPage( *replay._pView ) == CaseViewPage::Log );
    live._manager.endPlay();
}

/** @brief [DialogueScreensTest] 기록된 메뉴 명령은 함수 이름으로 불리고, `FUNCTION( Command )` 가 아닌 반사 함수(`pickRow` — 결과 형식은 같다)의 이름은 알리고 건너뛴다(기록이 다른 함수를 부르지 못한다) */
SW_TEST_CASE( DialogueScreensTest, RecordedCaseCommandCallsOnlyRowCommands )
{
    using Internal = DialogueScreensTestInternal;
    SW_EXPECT_LOG( "GameCommand.CallUnknown" );
    Internal::World<CaseViewComponent> replay;
    SW_REQUIRE_TRUE( replay.populate() );
    SW_REQUIRE_TRUE( replay._pRunner->startDialogue() );
    ControlSystem::replayCommands( replay._manager, Internal::makeCaseCommand( "Guide", "pickRow", 3 ), 0 );
    SW_EXPECT_TRUE( replay._pRunner->getState() == DialogueRunnerState::WaitingForChoice );
    ControlSystem::replayCommands( replay._manager, Internal::makeCaseCommand( "Guide", "choose", 1 ), 0 );
    SW_EXPECT_EQUAL( Internal::kStayNode, replay._pRunner->getCurrentNodeID() );
}

SW_TEST_FILE_END()
