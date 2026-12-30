// CaseComponentsTest — 추리 어드벤처 규칙: 러너의 자물쇠 · 버릇 · 외침 · 3D 살피기, 조사 컴포넌트, 감식 컴포넌트(nogpu).
#include "pch.h"

#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Deduction/ForensicComponent.h"
#include "Game/Framework/Runtime/Gameplay/Deduction/InvestigationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestCaseComponents )

using namespace sw;

namespace
{
    constexpr uint32 kStart = 1;
    constexpr uint32 kKey   = 2;
    constexpr uint32 kLock  = 3;
    constexpr uint32 kTic   = 4;
    constexpr uint32 kOpen  = 5;
    constexpr uint32 kOver  = 6;

    /** @brief 열쇠를 주는 줄, 자물쇠 문장(열쇠로 깨짐), 버릇 문장, 외침이 있는 결말입니다. 신뢰 2. */
    DialogueGraphAsset makeCase()
    {
        DialogueGraphAsset asset{};
        asset._maxTrust     = 2;
        asset._gameOverNode = kOver;
        DialogueRecordItem key{ hashed_string( "key" ), "Key", { "A key", "A key with a mark" } };
        key._detailYaw       = 180.0f;
        key._detailTolerance = 30.0f;
        key._detailRevision  = 1;
        asset._listEvidence.push_back( key );
        const auto add = [&asset]( uint32 id, DialogueAssetNodeType type, const utf8* pText ) -> DialogueAssetNode&
        {
            DialogueAssetNode node{};
            node._id   = id;
            node._type = type;
            node._text = pText;
            asset._listNode.push_back( node );
            return asset._listNode.back();
        };
        (void)add( kStart, DialogueAssetNodeType::Start, "" );
        add( kKey, DialogueAssetNodeType::Dialogue, "A key" )._grant = hashed_string( "key" );
        DialogueAssetNode& lock                                      = add( kLock, DialogueAssetNodeType::Statement, "I never had a key" );
        lock._evidence                                               = hashed_string( "key" );
        lock._locks                                                  = 1;
        DialogueAssetNode& tic                                       = add( kTic, DialogueAssetNodeType::Statement, "I was at the fair all evening long" );
        tic._tellFrom                                                = 0.25f;
        tic._tellTo                                                  = 0.9f;
        DialogueAssetNode& open                                      = add( kOpen, DialogueAssetNodeType::Dialogue, "Your hand shook" );
        open._shout                                                  = "There";
        open._trustRestore                                           = 1;
        (void)add( kOver, DialogueAssetNodeType::Dialogue, "Enough" );
        const auto link = [&asset]( uint32 linkID, uint32 from, uint32 offset, uint32 to )
        { asset._listLink.push_back( DialogueAssetLink{ linkID, DialogueGraphAsset::encodePin( from, offset ), DialogueGraphAsset::encodeInputPin( to ) } ); };
        link( 1, kStart, DialogueGraphAsset::kPinOffsetOut, kKey );
        link( 2, kKey, DialogueGraphAsset::kPinOffsetOut, kLock );
        link( 3, kLock, DialogueGraphAsset::kPinOffsetPresent, kTic );
        link( 4, kTic, DialogueGraphAsset::kPinOffsetPresent, kOpen );
        return asset;
    }
} // namespace

/** @brief [CaseComponentsTest] 3D 살피기는 숨은 면을 앞으로 돌려야 설명이 갱신되고, 가지지 않은 증거는 못 살핀다 */
SW_TEST_CASE( CaseComponentsTest, HiddenDetailShowsOnlyFromItsSide )
{
    GameObject              owner;
    DialogueRunnerComponent runner{ owner };
    runner.setGraph( makeCase() );
    SW_EXPECT_FALSE( runner.inspect( "key" ) );
    SW_REQUIRE_TRUE( runner.grantRecordItem( hashed_string( "key" ), 0 ) );
    SW_EXPECT_FALSE( runner.grantRecordItem( hashed_string( "key" ), 2 ) ); // 없는 개정
    SW_EXPECT_FALSE( runner.grantRecordItem( hashed_string( "none" ), 0 ) );
    SW_REQUIRE_TRUE( runner.inspect( "key" ) );
    SW_EXPECT_FALSE( runner.examineRecordItem() );
    SW_REQUIRE_TRUE( runner.rotateEvidence( 200.0f, 0.0f ) ); // -160 도는 180 에서 20 도 벗어난다
    SW_EXPECT_TRUE( runner.examineRecordItem() );
    SW_EXPECT_EQUAL( 1, DialogueRunnerComponentTestAccess::findEvidenceRevision( runner, hashed_string( "key" ) ).value_or( -1 ) );
    SW_REQUIRE_TRUE( runner.startDialogue() ); // 줄이 뜨면 살피기가 닫힌다
    SW_EXPECT_TRUE( runner.getInspected().empty() );
}

/** @brief [CaseComponentsTest] 자물쇠를 풀고, 버릇 구간에서만 외침이 맞으며, 외침은 대화가 끝난 뒤에도 제 시간에 사라진다 */
SW_TEST_CASE( CaseComponentsTest, MindLockTicAndShout )
{
    GameObject              owner;
    DialogueRunnerComponent runner{ owner };
    runner.setGraph( makeCase() );
    SW_REQUIRE_TRUE( runner.startDialogue() );
    SW_REQUIRE_TRUE( runner.advance() );
    SW_EXPECT_EQUAL( 1, runner.countLocks() );
    SW_EXPECT_FALSE( runner.perceive() ); // 버릇이 없는 문장
    SW_REQUIRE_TRUE( runner.present( "key" ) );
    SW_EXPECT_EQUAL( kTic, runner.getCurrentNodeID() );
    SW_EXPECT_EQUAL( 0, runner.countLocks() );

    SW_EXPECT_FALSE( runner.catchTic() ); // 집중 전에는 벌이 없다
    SW_EXPECT_EQUAL( 2, runner.getTrust() );
    SW_REQUIRE_TRUE( runner.perceive() );
    SW_EXPECT_FALSE( runner.catchTic() ); // 아직 한 글자도 안 나왔다
    SW_EXPECT_EQUAL( 1, runner.getTrust() );
    SW_EXPECT_FALSE( runner.isTicShowing() );
    DialogueRunnerComponentTestAccess::update( runner, GameSeconds{ 2.0f } ); // 화자 없는 줄은 느리게라도 절반쯤 나온다
    SW_EXPECT_TRUE( runner.isTicShowing() );
    SW_REQUIRE_TRUE( runner.catchTic() );
    SW_EXPECT_EQUAL( kOpen, runner.getCurrentNodeID() );
    SW_EXPECT_FALSE( runner.isPerceiving() );
    SW_EXPECT_EQUAL( 2, runner.getTrust() ); // 결말 줄이 신뢰를 되돌린다

    SW_EXPECT_TRUE( runner.isShouting() );
    SW_EXPECT_TRUE( runner.getShoutText() == "There" );
    SW_REQUIRE_TRUE( runner.advance() ); // 다음 줄이 없어 대화가 끝난다
    DialogueRunnerComponentTestAccess::update( runner, GameSeconds{ 10.0f } );
    SW_EXPECT_FALSE( runner.isShouting() );
}

/** @brief [CaseComponentsTest] 흔적이 없는 버릇 · 개정 없는 숨은 면은 읽기 오류다 */
SW_TEST_CASE( CaseComponentsTest, RejectsBrokenCaseData )
{
    SW_EXPECT_LOG( "Dialogue.EvidenceDetailInvalid" );
    SW_EXPECT_LOG( "Dialogue.TicInvalid" );
    DialogueGraphAsset asset = makeCase();
    asset._listEvidence.front()._detailRevision = 5;
    DialogueGraphAsset loaded{};
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( asset.toXML() ) );

    asset                                       = makeCase();
    asset._listNode[1]._tellTo                  = 0.5f; // 증언이 아닌 줄의 버릇
    SW_EXPECT_FALSE( loaded.loadFromDetachedText( asset.toXML() ) );
    SW_EXPECT_TRUE( loaded.loadFromDetachedText( makeCase().toXML() ) );
}

/** @brief [CaseComponentsTest] 조사: 지금 장소의 열린 지점만 살피고, 정한 증거를 보이면 true, 잇기는 정한 짝만 */
SW_TEST_CASE( CaseComponentsTest, InvestigationOpensSpotsByPlaceAndEvidence )
{
    GameObjectManager        manager;
    GameObject*              pObject        = manager.createGameObject( hashed_string( "Case" ) );
    DialogueRunnerComponent* pRunner        = pObject->addComponent<DialogueRunnerComponent>();
    InvestigationComponent*  pInvestigation = pObject->addComponent<InvestigationComponent>();
    pRunner->setGraph( makeCase() );
    pInvestigation->_listLocation = { InvestigationLocation{ hashed_string( "hall" ), "Hall" }, InvestigationLocation{ hashed_string( "yard" ), "Yard" } };
    pInvestigation->_listSpot     = { InvestigationSpot{ hashed_string( "table" ), hashed_string( "hall" ), "Table", kKey },
                                      InvestigationSpot{ hashed_string( "guard" ), hashed_string( "yard" ), "Guard", kOver, hashed_string( "key" ) } };
    pInvestigation->_listReaction = { InvestigationReaction{ hashed_string( "guard" ), hashed_string( "key" ), kOpen } };
    manager.beginPlay();

    SW_EXPECT_TRUE( string( pInvestigation->getLocation().c_str() ) == "hall" );
    SW_EXPECT_EQUAL( 1u, pInvestigation->countRemaining() );
    SW_EXPECT_FALSE( pInvestigation->examine( "guard" ) ); // 다른 장소
    SW_REQUIRE_TRUE( pInvestigation->examine( "table" ) );
    SW_EXPECT_TRUE( pInvestigation->isExamined( hashed_string( "table" ) ) );
    SW_EXPECT_FALSE( pInvestigation->move( "yard" ) ); // 대화 중
    pRunner->stopDialogue();
    SW_REQUIRE_TRUE( pInvestigation->move( "yard" ) );
    SW_EXPECT_FALSE( pInvestigation->move( "cellar" ) );
    SW_REQUIRE_TRUE( pInvestigation->show( "guard", "key" ) );
    SW_EXPECT_EQUAL( kOpen, pRunner->getCurrentNodeID() );
    pRunner->stopDialogue();
    SW_EXPECT_FALSE( pInvestigation->connect( "key", "key" ) ); // 정한 짝이 없다
    manager.endPlay();
}

/** @brief [CaseComponentsTest] 감식: 도구의 반경 · 필요한 몫 · 기회 · 후보 대조, 결과는 법정 기록에 든다 */
SW_TEST_CASE( CaseComponentsTest, ForensicTraceAndMatch )
{
    ForensicTest trace{};
    trace._width      = 3;
    trace._height     = 2;
    trace._listTarget = { 1, 4 };
    vector<int32> listRevealed;
    SW_EXPECT_FALSE( trace.reveal( 3, 0, listRevealed ) ); // 격자 밖
    SW_REQUIRE_TRUE( trace.reveal( 1, 0, listRevealed ) );
    SW_EXPECT_FALSE( trace.isShown( listRevealed ) );
    trace._radius = 1;
    SW_REQUIRE_TRUE( trace.reveal( 1, 0, listRevealed ) );
    SW_EXPECT_TRUE( trace.isShown( listRevealed ) );
    SW_EXPECT_EQUAL( size_t( 2 ), listRevealed.size() ); // 드러난 칸은 한 번만 센다

    GameObjectManager        manager;
    GameObject*              pObject   = manager.createGameObject( hashed_string( "Case" ) );
    DialogueRunnerComponent* pRunner   = pObject->addComponent<DialogueRunnerComponent>();
    ForensicComponent*       pForensic = pObject->addComponent<ForensicComponent>();
    pRunner->setGraph( makeCase() );
    ForensicTest test{};
    test._id             = hashed_string( "print" );
    test._width          = 4;
    test._height         = 1;
    test._listTarget     = { 2 };
    test._tries          = 2;
    test._listCandidate  = { hashed_string( "cook" ), hashed_string( "smith" ) };
    test._answer         = hashed_string( "smith" );
    test._evidence       = hashed_string( "key" );
    test._revision       = 1;
    pForensic->_listTest = { test };
    manager.beginPlay();

    SW_EXPECT_FALSE( pForensic->apply( 0, 0 ) ); // 시작 전
    SW_REQUIRE_TRUE( pForensic->begin( "print" ) );
    SW_REQUIRE_TRUE( pForensic->apply( 0, 0 ) );
    SW_REQUIRE_TRUE( pForensic->apply( 1, 0 ) );
    SW_EXPECT_EQUAL( 0, pForensic->getUses() ); // 기회를 다 쓰면 처음부터
    SW_REQUIRE_TRUE( pForensic->apply( 2, 0 ) );
    SW_EXPECT_FALSE( pForensic->match( "cook" ) );
    SW_REQUIRE_TRUE( pForensic->match( "smith" ) );
    SW_EXPECT_TRUE( pForensic->isSolved( hashed_string( "print" ) ) );
    SW_EXPECT_FALSE( pForensic->begin( "print" ) );
    SW_EXPECT_EQUAL( 1, DialogueRunnerComponentTestAccess::findEvidenceRevision( *pRunner, hashed_string( "key" ) ).value_or( -1 ) );
    manager.endPlay();
}

SW_TEST_FILE_END()
