#include "pch.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/PairedAnimationEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPairedAnimationEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도
} // namespace

// 끌기 한 번(프레임마다 편집)은 되돌리기 한 단계다. 오프셋 기즈모도 같은 창구 · 같은 읽기 함수를 지난다(`PairedAnimationPanel::readEditInteraction`).
SW_TEST_CASE( PairedAnimationEditModelTest, DragIsOneUndoStep )
{
    CommandStack             modelStack{ kTestLimit };
    EditInteraction          interaction{ EditInteraction::Continuous }; // 창의 읽기 함수 자리 — 끄는 중이다
    PairedAnimationEditModel model{ modelStack, SW_DELEGATE_LAMBDA( PairedAnimationEditModel::InteractionDelegate, [&interaction]()
    { return interaction; } ) };
    const Duration           before = model.getContent()._duration;
    for ( uint32 step = 1; step <= 4; ++step )
    {
        SW_REQUIRE_TRUE( model.setDuration( 1.0f + 0.5f * static_cast<float32>( step ) ).has_value() );
        model.flushEdit();
    }
    SW_EXPECT_EQUAL( size_t{ 0 }, modelStack.getCommandCount() );
    SW_EXPECT_FALSE( model.setDuration( -1.0f ).has_value() ); // 거절한 편집은 쥔 구간을 건드리지 않는다
    interaction = EditInteraction::Commit;                     // 놓았다
    model.flushEdit();
    SW_EXPECT_EQUAL( size_t{ 1 }, modelStack.getCommandCount() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_TRUE( before == model.getContent()._duration );
    SW_EXPECT_FALSE( model.isUnsaved() );
}

// 고른 알림은 번호라, 새 문서를 읽거나 알림을 지운 뒤에도 남으면 고르지 않은 키가 강조된다.
SW_TEST_CASE( PairedAnimationEditModelTest, LoadAndRemoveClearNotifySelection )
{
    constexpr const utf8*    kAsset = "common/animation/bow/bow_shoot.pairedanim.xml"; // 알림 ReleaseArrow 하나
    CommandStack             modelStack{ kTestLimit };
    PairedAnimationEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.loadDocument( kAsset ) == ToolAssetLoadResult::Loaded );
    SW_REQUIRE_EQUAL( size_t{ 1 }, model.getContent()._listNotify.size() );
    SW_EXPECT_EQUAL( -1, model.getSelectedNotify() );

    model.selectNotify( 1 ); // 범위 밖은 고름을 푼다
    SW_EXPECT_EQUAL( -1, model.getSelectedNotify() );
    model.selectNotify( 0 );
    SW_EXPECT_EQUAL( 0, model.getSelectedNotify() );
    SW_REQUIRE_TRUE( model.loadDocument( kAsset ) == ToolAssetLoadResult::Loaded );
    SW_EXPECT_EQUAL( -1, model.getSelectedNotify() );

    model.selectNotify( 0 );
    SW_REQUIRE_TRUE( model.removeNotify( 0 ).has_value() );
    SW_EXPECT_EQUAL( -1, model.getSelectedNotify() );
    SW_REQUIRE_TRUE( modelStack.undo() ); // 되돌려 알림이 돌아와도 고름은 풀린 채다
    SW_EXPECT_EQUAL( -1, model.getSelectedNotify() );

    SW_REQUIRE_TRUE( model.addNotify( hashed_string( "Added" ), model.getContent()._listRole[0]._name, 0.0f ).has_value() ); // 더한 알림을 고른다
    SW_EXPECT_EQUAL( 1, model.getSelectedNotify() );
}

SW_TEST_FILE_END()
