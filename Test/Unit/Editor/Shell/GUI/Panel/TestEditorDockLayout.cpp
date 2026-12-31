// EditorDockLayoutTest — 기본 배치의 나눔 비율과 배치 파일(imgui.ini)의 워커 쓰기.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <imgui.h>

SW_TEST_FILE_BEGIN( TestEditorDockLayout )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorDockLayoutTestAccess @brief `EditorDockLayout` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorDockLayoutTestAccess
    {
        static constexpr const utf8* kComputeDefaultDockSplit = "computeDefaultDockSplit";

        static optional<EditorDefaultDockSplit> computeDefaultDockSplit( const float2& dockspaceSize, const float2& textCellSize ) { return test::ReflectedMethod<optional<EditorDefaultDockSplit>( const float2&, const float2& )>::callStatic<EditorDockLayout>( kComputeDefaultDockSplit, dockspaceSize, textCellSize ); }
    };

    /** @struct ImGuiLayoutTestUtil @brief 실행 중인 에디터의 ImGui 와 떨어진 컨텍스트 하나에서 배치 파일 쓰기를 봅니다. 창 하나의 자리가 배치 내용이다. */
    struct ImGuiLayoutTestUtil
    {
        static constexpr const utf8* kPathField = "_imguiINIPath";

        ImGuiContext* _pPrevious;
        ImGuiContext* _pContext;

        ImGuiLayoutTestUtil()
            : _pPrevious{ ImGui::GetCurrentContext() }
            , _pContext{ ImGui::CreateContext() }
        {
            ImGui::SetCurrentContext( _pContext );
        }

        ~ImGuiLayoutTestUtil()
        {
            ImGui::SetCurrentContext( _pPrevious );
            ImGui::DestroyContext( _pContext );
        }

        ImGuiLayoutTestUtil( const ImGuiLayoutTestUtil& )            = delete;
        ImGuiLayoutTestUtil& operator=( const ImGuiLayoutTestUtil& ) = delete;

        /** @brief 배치를 바꾸고 ImGui 처럼 저장할 때라고 알립니다. */
        static void moveWindow( string_view position )
        {
            string text{ "[Window][Probe]\n" };
            text += position;
            text += "\nSize=100,100\n";
            ImGui::LoadIniSettingsFromMemory( text.c_str(), text.size() );
            ImGui::GetIO().WantSaveIniSettings = true;
        }

        /** @brief 깃발이 내려갈 때까지 프레임마다 하듯 `saveChangedImGuiLayout` 을 부릅니다. 도는 쓰기가 있으면 그것이 끝난 뒤에야 내려간다. */
        static bool saveUntilAccepted( EditorDockLayout& dock )
        {
            return test::TestRunner::waitUntil( [&dock]
            {
                dock.saveChangedImGuiLayout();
                return ImGui::GetIO().WantSaveIniSettings == false;
            } );
        }

        static bool isWritten( const AbsolutePath& path, string_view position )
        {
            string text;
            return FileUtil::readTextFile( path, text ).has_value() && text.find( position ) != string::npos;
        }
    };

    const float2 kTextCell{ 7.0f, 17.0f };

    bool isUnitRatio( float32 ratio )
    {
        return 0.0f < ratio && ratio < 1.0f; // NaN 은 두 비교 모두 거짓이다
    }
} // namespace

/**
 * @brief [EditorDockLayoutTest] 최소화한 창(0×0)처럼 작은 도크스페이스는 나누지 않는다 — 나누면 0 / 0 비율이 NaN 으로 도크 트리에 굳었다
 */
SW_TEST_CASE( EditorDockLayoutTest, ATinyDockspaceIsNotSplit )
{
    SW_EXPECT_FALSE( EditorDockLayoutTestAccess::computeDefaultDockSplit( float2{ 0.0f, 0.0f }, kTextCell ).has_value() );
    SW_EXPECT_FALSE( EditorDockLayoutTestAccess::computeDefaultDockSplit( float2{ 1920.0f, 0.0f }, kTextCell ).has_value() );
    SW_EXPECT_FALSE( EditorDockLayoutTestAccess::computeDefaultDockSplit( float2{ 0.0f, 1080.0f }, kTextCell ).has_value() );
}

/**
 * @brief [EditorDockLayoutTest] 나눌 수 있는 도크스페이스는 모든 비율이 0 과 1 사이이고, 좌우 도크 합은 폭의 절반을 넘지 않는다
 */
SW_TEST_CASE( EditorDockLayoutTest, SplitRatiosStayInsideTheDockspace )
{
    for ( const float32 width : { 200.0f, 800.0f, 1920.0f, 3840.0f } )
    {
        const optional<EditorDefaultDockSplit> split = EditorDockLayoutTestAccess::computeDefaultDockSplit( float2{ width, 600.0f }, kTextCell );
        SW_REQUIRE_TRUE( split.has_value() );
        SW_EXPECT_TRUE( isUnitRatio( split->_leftRatio ) );
        SW_EXPECT_TRUE( isUnitRatio( split->_rightRatio ) );
        SW_EXPECT_TRUE( isUnitRatio( split->_bottomRatio ) );
        const float32 sideWidth = split->_leftRatio * width + split->_rightRatio * width * ( 1.0f - split->_leftRatio );
        SW_EXPECT_TRUE( sideWidth <= width * 0.5f + 0.01f );
    }
}

/**
 * @brief [EditorDockLayoutTest] 바뀐 배치는 ImGui 가 아니라 워커 잡이 쓴다. 쓰기가 도는 동안 바뀐 배치도 잃지 않고 마지막 것이 파일에 남는다
 */
SW_TEST_CASE( EditorDockLayoutTest, ChangedLayoutIsWrittenByTheJobAndTheLastOneWins )
{
    ImGuiLayoutTestUtil   probe;
    const AbsolutePath path = test::TestRunner::makeScratchPath( "docklayout" ).join( "imgui.ini" );
    EditorDockLayout   dock;
    AbsolutePath&      dockPath = test::ReflectedFieldRead::edit<AbsolutePath>( dock, ImGuiLayoutTestUtil::kPathField );
    dockPath                    = path;
    dock.loadImGuiLayout();
    SW_EXPECT_NULL( ImGui::GetIO().IniFilename );

    dock.saveChangedImGuiLayout();
    SW_EXPECT_FALSE( FileUtil::exists( path ) ); // 바뀌지 않았으면 쓰지 않는다

    ImGuiLayoutTestUtil::moveWindow( "Pos=11,12" );
    SW_REQUIRE_TRUE( ImGuiLayoutTestUtil::saveUntilAccepted( dock ) );
    ImGuiLayoutTestUtil::moveWindow( "Pos=21,22" ); // 앞 쓰기가 아직 돌 수 있다
    SW_REQUIRE_TRUE( ImGuiLayoutTestUtil::saveUntilAccepted( dock ) );

    // 경로를 비운 저장은 쓰지 않고 깃발만 내린다 — 깃발은 도는 쓰기가 끝나야 내려가므로 잡이 끝난 것을 안다.
    dockPath                            = {};
    ImGui::GetIO().WantSaveIniSettings = true;
    SW_REQUIRE_TRUE( ImGuiLayoutTestUtil::saveUntilAccepted( dock ) );
    SW_EXPECT_TRUE( ImGuiLayoutTestUtil::isWritten( path, "Pos=21,22" ) );
}

/**
 * @brief [EditorDockLayoutTest] 종료 저장은 도는 쓰기가 끝난 뒤에 써서 앞 배치가 마지막 배치를 덮지 않는다
 */
SW_TEST_CASE( EditorDockLayoutTest, SaveOnExitWritesAfterTheRunningJob )
{
    ImGuiLayoutTestUtil   probe;
    const AbsolutePath path = test::TestRunner::makeScratchPath( "docklayoutexit" ).join( "imgui.ini" );
    EditorDockLayout   dock;
    test::ReflectedFieldRead::edit<AbsolutePath>( dock, ImGuiLayoutTestUtil::kPathField ) = path;
    dock.loadImGuiLayout();

    ImGuiLayoutTestUtil::moveWindow( "Pos=11,12" );
    SW_REQUIRE_TRUE( ImGuiLayoutTestUtil::saveUntilAccepted( dock ) );
    ImGuiLayoutTestUtil::moveWindow( "Pos=31,32" );
    dock.save();
    SW_EXPECT_TRUE( ImGuiLayoutTestUtil::isWritten( path, "Pos=31,32" ) );
}

SW_TEST_FILE_END()
