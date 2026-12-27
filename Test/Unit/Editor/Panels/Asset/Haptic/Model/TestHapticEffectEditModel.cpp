#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/Asset/Haptic/Model/HapticEffectEditModel.h"
#include "Editor/Panels/Asset/Haptic/Model/HapticPreviewModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHapticEffectEditModel )

// HapticEffectEditModelTest — 진동 효과 편집 모델: 두 키 사이 · 끝에 키 더하기, 첫 키 빼기, 곡선 표본, 로더가 거절하는 편집, 재생 자리.
// 명령마다 실행 → 되돌리기 한 단계를 보고, 고친 원문을 런타임(`HapticEffectDef`)으로 다시 읽어 같은 값인지 본다. 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    constexpr const utf8* kRampXML = "<HapticEffectDef>\n"
                                     "  <_listKey>\n"
                                     "    <!-- 세게 -->\n"
                                     "    <HapticKeyDef _time=\"0\" _low=\"1\" _high=\"0.5\"/>\n"
                                     "    <HapticKeyDef _time=\"0.5\" _low=\"0\" _high=\"0\"/>\n"
                                     "  </_listKey>\n"
                                     "</HapticEffectDef>\n";

    constexpr float32 kTolerance = MathUtil::kLooseEpsilon;
} // namespace

// 두 키 사이에 더한 키는 가운데 시각 · 세기라 곡선이 그대로고, 끝에 더한 키는 정해진 간격 뒤에 같은 세기로 선다. 되돌리면 원문이 그대로 돌아온다.
SW_TEST_CASE( HapticEffectEditModelTest, AddedKeyKeepsTheCurve )
{
    CommandStack          modelStack{ kTestLimit };
    HapticEffectEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kRampXML ) );

    SW_REQUIRE_TRUE( model.addKey( 0 ) );
    HapticEffectDef reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "HapticEffectEditModelTest" ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), reloaded._listKey.size() );
    SW_EXPECT_NEAR( 0.25f, reloaded._listKey[1]._time, kTolerance );
    SW_EXPECT_NEAR( 0.5f, reloaded._listKey[1]._low, kTolerance );
    SW_EXPECT_NEAR( 0.25f, reloaded._listKey[1]._high, kTolerance );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 세게 -->" ) != string::npos );

    SW_REQUIRE_TRUE( model.addKey( 2 ) );
    SW_REQUIRE_EQUAL( size_t( 4 ), model.getKeyElements().size() );
    SW_EXPECT_NEAR( 0.5f + HapticEffectEditModel::kNewKeyInterval.toSecondsFloat32(), model.getEffect()._listKey[3]._time, kTolerance );
    SW_EXPECT_NEAR( 0.0f, model.getEffect()._listKey[3]._low, kTolerance );
    SW_EXPECT_FALSE( model.addKey( 9 ) );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kRampXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( modelStack.undo() );
}

// 첫 키를 빼면 다음 키가 0 초로 와 효과가 남는다. 마지막 남은 키와 시각의 차례를 깨는 편집은 로더가 거절해 문서가 그대로다.
SW_TEST_CASE( HapticEffectEditModelTest, RemovingTheFirstKeyKeepsAValidEffect )
{
    CommandStack          modelStack{ kTestLimit };
    HapticEffectEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kRampXML ) );

    SW_EXPECT_LOG( "HapticEffect.BadKey" ); // 틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    CatalogFieldRow time{};
    time._name = "_time";
    SW_EXPECT_FALSE( model.commitField( model.getKeyElements()[1], time, "0" ) );
    SW_EXPECT_EQUAL( string( kRampXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( model.getDocument().getError().empty() );

    SW_REQUIRE_TRUE( model.removeKey( 0 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getEffect()._listKey.size() );
    SW_EXPECT_NEAR( 0.0f, model.getEffect()._listKey[0]._time, kTolerance );
    SW_EXPECT_NEAR( 0.0f, model.getEffect()._listKey[0]._low, kTolerance );

    SW_EXPECT_LOG( "HapticEffect.NoKeys" );
    SW_EXPECT_FALSE( model.removeKey( 0 ) );
    SW_EXPECT_EQUAL( size_t( 1 ), model.getKeyElements().size() );
}

// 곡선의 표본은 0 초의 값에서 시작해 마지막 키의 값에서 끝난다. 반복하는 효과도 끝 표본이 처음으로 감기지 않는다.
SW_TEST_CASE( HapticEffectEditModelTest, CurvesCoverOnePlayback )
{
    CommandStack          modelStack{ kTestLimit };
    HapticEffectEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kRampXML ) );
    CatalogFieldRow loop{};
    loop._name = "_loopMode";
    SW_REQUIRE_TRUE( model.commitField( model.getDocument().getParsed().getRootIndex(), loop, "Loop" ) );

    vector<float32> listLow;
    vector<float32> listHigh;
    model.collectCurves( 3, listLow, listHigh );
    SW_REQUIRE_EQUAL( size_t( 3 ), listLow.size() );
    SW_REQUIRE_EQUAL( size_t( 3 ), listHigh.size() );
    SW_EXPECT_NEAR( 1.0f, listLow[0], kTolerance );
    SW_EXPECT_NEAR( 0.5f, listLow[1], kTolerance );
    SW_EXPECT_NEAR( 0.0f, listLow[2], kTolerance );
    SW_EXPECT_NEAR( 0.25f, listHigh[1], kTolerance );
}

// 재생 자리는 한 번 재생이면 끝에서 멈추고, 반복이면 처음으로, 되짚기면 거꾸로 간다.
SW_TEST_CASE( HapticEffectEditModelTest, PreviewFollowsTheLoopMode )
{
    HapticEffectDef effect;
    SW_REQUIRE_TRUE( effect.loadFromDetachedText( kRampXML, "HapticEffectEditModelTest" ) );

    HapticPreviewModel preview;
    preview.play( effect );
    preview.advance( 0.25f );
    SW_EXPECT_TRUE( preview.isPlaying() );
    SW_EXPECT_NEAR( 0.5f, preview.computeCurveRatio(), kTolerance );
    preview.advance( 0.3f );
    SW_EXPECT_FALSE( preview.isPlaying() );

    effect._loopMode = LoopMode::Loop;
    preview.play( effect );
    preview.advance( 0.625f );
    SW_EXPECT_NEAR( 0.25f, preview.computeCurveRatio(), kTolerance );

    effect._loopMode = LoopMode::PingPong;
    preview.play( effect );
    preview.advance( 0.625f );
    SW_EXPECT_NEAR( 0.75f, preview.computeCurveRatio(), kTolerance );
    preview.stop();
    SW_EXPECT_FALSE( preview.isPlaying() );
}

// 조건(`_when`)이 원소를 뺀 문서는 원문의 원소 수와 런타임 값의 수가 달라 번호로 짝지을 수 없다. 행을 모두 비우고 편집을 거절하며 까닭을 남긴다.
SW_TEST_CASE( HapticEffectEditModelTest, ConditionRemovedKeyEmptiesTheRows )
{
    constexpr const utf8* kConditionalXML = "<HapticEffectDef><_listKey>"
                                            "<HapticKeyDef _time=\"0\" _low=\"1\" _high=\"0.5\"/>"
                                            "<HapticKeyDef _time=\"0.25\" _low=\"1\" _high=\"0.5\"><_when _if=\"!platform.android\" _op=\"Remove\"/></HapticKeyDef>"
                                            "<HapticKeyDef _time=\"0.5\" _low=\"0\" _high=\"0\"/>"
                                            "</_listKey></HapticEffectDef>";
    CommandStack          modelStack{ kTestLimit };
    HapticEffectEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kConditionalXML ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getEffect()._listKey.size() );
    SW_EXPECT_TRUE( model.hasRowMismatch() );
    SW_EXPECT_TRUE( model.getKeyElements().empty() );
    SW_EXPECT_FALSE( model.addKey( 0 ) );

    SW_REQUIRE_TRUE( model.load( kRampXML ) );
    SW_EXPECT_FALSE( model.hasRowMismatch() );
    SW_EXPECT_EQUAL( size_t( 2 ), model.getKeyElements().size() );
}

SW_TEST_FILE_END()
