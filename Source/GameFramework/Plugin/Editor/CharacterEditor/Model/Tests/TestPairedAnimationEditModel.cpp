#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/EditInteraction.h"

#include "GameFramework/Plugin/Editor/CharacterEditor/Model/PairedAnimationEditModel.h"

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
