/**
 * @file TestUndoStepArgument.cpp
 * @brief 되돌리기 단계 인자의 목록 읽기가 개수를 남은 바이트와 견주는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Editor/Base/Workspace/Undo/UndoStep.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestUndoStepArgument )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [UndoStepArgumentTest] 목록은 적은 대로 되읽힌다(단순 복사 원소 · 글 원소 · 빈 목록)
 */
SW_TEST_CASE( UndoStepArgumentTest, ListsRoundTrip )
{
    const vector<uint32> listNumber = { 3u, 1u, 4u };
    const vector<string> listText   = { "a", "", "bc" };
    Archive              writer;
    editor::UndoStep::writeUndoArgument( writer, listNumber );
    editor::UndoStep::writeUndoArgument( writer, listText );
    editor::UndoStep::writeUndoArgument( writer, vector<uint32>{} );

    Archive        reader( writer.getData(), writer.getSize() );
    vector<uint32> listReadNumber;
    vector<string> listReadText;
    vector<uint32> listReadEmpty{ 7u };
    SW_REQUIRE_TRUE( editor::UndoStep::readUndoArgument( reader, listReadNumber ) );
    SW_REQUIRE_TRUE( editor::UndoStep::readUndoArgument( reader, listReadText ) );
    SW_REQUIRE_TRUE( editor::UndoStep::readUndoArgument( reader, listReadEmpty ) );
    SW_EXPECT_TRUE( listReadNumber == listNumber );
    SW_EXPECT_TRUE( listReadText == listText );
    SW_EXPECT_TRUE( listReadEmpty.empty() );
}

/**
 * @brief [UndoStepArgumentTest] 남은 바이트로 담을 수 없는 개수는 목록을 늘리기 전에 거절한다
 * @details 결함이면 깨진 개수(모듈 리로드 · 상태 표를 지난 바이트)대로 먼저 크기를 잡아, 읽기가 지기 전에 거대한 할당을 한다.
 */
SW_TEST_CASE( UndoStepArgumentTest, CountBeyondTheBytesIsRejectedBeforeResize )
{
    Archive writer;
    editor::UndoStep::writeUndoArgument( writer, uint64{ 1ull << 20 } ); // 원소 1M 개라 적고 원소는 없다
    Archive        reader( writer.getData(), writer.getSize() );
    vector<uint64> listValue;
    SW_EXPECT_FALSE( editor::UndoStep::readUndoArgument( reader, listValue ) );
    SW_EXPECT_TRUE( listValue.empty() );
    SW_EXPECT_TRUE( listValue.capacity() == 0 );
}

SW_TEST_FILE_END()
