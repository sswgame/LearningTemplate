// CameraPresetViewModelTest: 프리셋 글을 읽어 첫 프리셋을 고르고, 뷰포트 자리는 바뀐 뒤 한 번만 내며, 대상 요가 따르는 프리셋의 자리를 돌린다.
// 시점 칸(거리 · 피벗 높이 · 각)을 고치면 미리보기 카메라 자리가 따라오고, 되돌리기 한 단계로 돌아오며, 고친 글을 런타임 로더가 같은 값으로 읽는다(데이터 왕복 — nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Plugin/Editor/CameraPresets/Model/CameraPresetViewModel.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCameraPresetViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct CameraPresetViewModelTestUtil
    {
        static constexpr UndoBufferLimit kStackLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도
        static constexpr float32         kTolerance = MathUtil::kCoarseEpsilon;
        /** @brief 미리보기 대상의 초점 높이입니다(바닥 -0.5 위 1.0 — 모델의 미리보기 씬 값). 수평으로 보는 궤도의 카메라 높이는 여기에 피벗 높이를 더한 값이다. */
        static constexpr float32 kFocusHeight = 0.5f;
        static constexpr size_t  kLevel       = 0; ///< 수평으로 보는 궤도(거리 10 · 피벗 높이 1.5)
        static constexpr size_t  kFollow      = 1; ///< 대상 뒤를 따르는 시점
        static constexpr size_t  kBare        = 2; ///< 시점 섹션을 적지 않은 프리셋

        static constexpr const utf8* kPresetXML = "<CameraPresetCatalog>\n"
                                                  "  <DefaultBlend curve=\"SmoothStep\" duration=\"0.5\"/>\n"
                                                  "  <!-- 수평 궤도 -->\n"
                                                  "  <Preset id=\"level\">\n"
                                                  "    <View mode=\"Orbit\" pitch=\"0\" yaw=\"0\" distance=\"10\" offset=\"0,1.5,0\"/>\n"
                                                  "    <Lens fieldOfViewY=\"45\" nearPlane=\"0.1\" farPlane=\"500\"/>\n"
                                                  "  </Preset>\n"
                                                  "  <Preset id=\"follow\">\n"
                                                  "    <View mode=\"Follow\" pitch=\"15\" yaw=\"0\" distance=\"6\" offset=\"0,1.6,0\"/>\n"
                                                  "    <Lens fieldOfViewY=\"60\" nearPlane=\"0.1\" farPlane=\"500\"/>\n"
                                                  "  </Preset>\n"
                                                  "  <Preset id=\"bare\">\n"
                                                  "    <Lens fieldOfViewY=\"45\" nearPlane=\"0.1\" farPlane=\"500\"/>\n"
                                                  "  </Preset>\n"
                                                  "</CameraPresetCatalog>\n";

        /** @brief 대상의 세로축에서 카메라까지의 수평 거리의 제곱입니다. */
        static float32 computeRangeSquared( const CameraPresetViewModel::ViewportPose& pose ) { return pose._position._x * pose._position._x + pose._position._z * pose._position._z; }
    };
} // namespace

/** @brief [CameraPresetViewModelTest] 읽기 전에는 고른 프리셋도 자리도 없고, 범위 밖 고르기는 무시한다 */
SW_TEST_CASE( CameraPresetViewModelTest, EmptyModelHasNoPose )
{
    using Util = CameraPresetViewModelTestUtil;
    const float2 imageSize{ 1280.0f, 720.0f };
    CommandStack             modelStack{ Util::kStackLimit };
    CameraPresetViewModel    model{ modelStack };
    CameraPresetViewModel::ViewportPose pose;
    SW_EXPECT_EQUAL( -1, model.getSelectedIndex() );
    SW_EXPECT_NULL( model.findSelectedPreset() );
    model.selectPreset( 0 );
    model.markViewportDirty();
    SW_EXPECT_EQUAL( -1, model.getSelectedIndex() );
    SW_EXPECT_FALSE( model.takeViewportPose( imageSize, pose ) );
}

/** @brief [CameraPresetViewModelTest] 읽으면 첫 프리셋을 고르고 자리를 한 번 낸다 — 고르기 · 더러움 표시 뒤에만 다시 낸다 */
SW_TEST_CASE( CameraPresetViewModelTest, PoseIsTakenOncePerChange )
{
    using Util = CameraPresetViewModelTestUtil;
    const float2 imageSize{ 1280.0f, 720.0f };
    CommandStack          modelStack{ Util::kStackLimit };
    CameraPresetViewModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( Util::kPresetXML ) );
    SW_REQUIRE_EQUAL( 3u, model.getPresetCount() );
    SW_EXPECT_EQUAL( 0, model.getSelectedIndex() );
    CameraPresetViewModel::ViewportPose pose;
    SW_EXPECT_TRUE( model.takeViewportPose( imageSize, pose ) );
    SW_EXPECT_TRUE( pose._fieldOfViewY > 0.0f );
    SW_EXPECT_FALSE( model.takeViewportPose( imageSize, pose ) );

    model.selectPreset( model.getPresetCount() ); // 범위 밖
    SW_EXPECT_FALSE( model.takeViewportPose( imageSize, pose ) );
    model.selectPreset( Util::kFollow );
    SW_EXPECT_EQUAL( 1, model.getSelectedIndex() );
    SW_EXPECT_TRUE( model.takeViewportPose( imageSize, pose ) );
    model.markViewportDirty();
    SW_EXPECT_TRUE( model.takeViewportPose( imageSize, pose ) );
}

/** @brief [CameraPresetViewModelTest] 따르는 프리셋(follow)은 대상 요를 반 바퀴 돌리면 카메라가 대상 반대쪽으로 간다 */
SW_TEST_CASE( CameraPresetViewModelTest, TargetYawTurnsTheFollowPose )
{
    using Util = CameraPresetViewModelTestUtil;
    const float2 imageSize{ 1280.0f, 720.0f };
    CommandStack          modelStack{ Util::kStackLimit };
    CameraPresetViewModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( Util::kPresetXML ) );
    CameraPresetViewModel::ViewportPose forward;
    CameraPresetViewModel::ViewportPose backward;
    model.selectPreset( Util::kFollow );
    SW_REQUIRE_TRUE( model.takeViewportPose( imageSize, forward ) );
    model.getMutableTargetYawDegrees() = 180.0f;
    model.markViewportDirty();
    SW_REQUIRE_TRUE( model.takeViewportPose( imageSize, backward ) );
    SW_EXPECT_NEAR( -forward._position._z, backward._position._z, 1.0e-2f );
    SW_EXPECT_NEAR( forward._position._y, backward._position._y, 1.0e-2f );
}

/** @brief [CameraPresetViewModelTest] 거리 · 피벗 높이를 고치면 미리보기 카메라 자리가 따라오고, 되돌리기 한 단계씩 돌아오며, 고친 글을 런타임 로더가 같은 값으로 읽는다 */
SW_TEST_CASE( CameraPresetViewModelTest, ViewEditsMoveThePreviewCameraAndRoundTrip )
{
    using Util = CameraPresetViewModelTestUtil;
    const float2 imageSize{ 1280.0f, 720.0f };
    CommandStack          modelStack{ Util::kStackLimit };
    CameraPresetViewModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( Util::kPresetXML ) );
    CameraPresetViewModel::ViewportPose pose;
    SW_REQUIRE_TRUE( model.takeViewportPose( imageSize, pose ) );
    SW_EXPECT_NEAR( Util::kFocusHeight + 1.5f, pose._position._y, Util::kTolerance ); // 수평으로 보는 궤도 — 높이는 피벗, 수평 거리는 거리 칸이다
    SW_EXPECT_NEAR( 100.0f, Util::computeRangeSquared( pose ), 1.0e-2f );

    SW_REQUIRE_TRUE( model.setViewNumber( XMLFields::getFieldAttributeName( &CameraViewDef::_distance ), 6.0f ) );
    SW_REQUIRE_TRUE( model.takeViewportPose( imageSize, pose ) ); // 편집이 카메라를 다시 놓게 한다
    SW_EXPECT_NEAR( 36.0f, Util::computeRangeSquared( pose ), 1.0e-2f );
    SW_REQUIRE_TRUE( model.setViewHeight( 3.0f ) );
    SW_REQUIRE_TRUE( model.takeViewportPose( imageSize, pose ) );
    SW_EXPECT_NEAR( Util::kFocusHeight + 3.0f, pose._position._y, Util::kTolerance );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 수평 궤도 -->" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().isUnsaved() );

    CameraPresetCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "CameraPresetViewModelTest" ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), reloaded.getCount() );
    SW_EXPECT_NEAR( 6.0f, reloaded.getAt( Util::kLevel )._view._distance, Util::kTolerance );
    SW_EXPECT_NEAR( 3.0f, reloaded.getAt( Util::kLevel )._view._offset._y, Util::kTolerance );
    SW_EXPECT_NEAR( 6.0f, reloaded.getAt( Util::kFollow )._view._distance, Util::kTolerance ); // 다른 프리셋은 그대로다

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_NEAR( 1.5f, model.getCatalog().getAt( Util::kLevel )._view._offset._y, Util::kTolerance );
    SW_EXPECT_NEAR( 6.0f, model.getCatalog().getAt( Util::kLevel )._view._distance, Util::kTolerance );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( Util::kPresetXML ), model.getDocument().getText() );
    SW_REQUIRE_TRUE( model.takeViewportPose( imageSize, pose ) ); // 되돌리기도 카메라를 다시 놓게 한다
    SW_EXPECT_NEAR( 100.0f, Util::computeRangeSquared( pose ), 1.0e-2f );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_NEAR( 6.0f, model.getCatalog().getAt( Util::kLevel )._view._distance, Util::kTolerance );
}

/** @brief [CameraPresetViewModelTest] 시점 섹션을 적지 않은 프리셋은 칸을 고칠 때 `<View>` 가 생기고, 각은 도로 적는다. 고른 프리셋이 없으면 고치지 않는다 */
SW_TEST_CASE( CameraPresetViewModelTest, ViewIsAddedToAPresetWithoutOne )
{
    using Util = CameraPresetViewModelTestUtil;
    CommandStack          modelStack{ Util::kStackLimit };
    CameraPresetViewModel model{ modelStack };
    SW_EXPECT_FALSE( model.setViewNumber( XMLFields::getFieldAttributeName( &CameraViewDef::_distance ), 4.0f ) ); // 연 글이 없다
    SW_REQUIRE_TRUE( model.load( Util::kPresetXML ) );
    model.selectPreset( Util::kBare );

    SW_REQUIRE_TRUE( model.setViewNumber( XMLFields::getFieldAttributeName( &CameraViewDef::_distance ), 4.0f ) );
    SW_EXPECT_EQUAL( 2, model.getSelectedIndex() ); // 고름은 편집을 넘어 그대로다
    SW_EXPECT_NEAR( 4.0f, model.getCatalog().getAt( Util::kBare )._view._distance, Util::kTolerance );
    SW_REQUIRE_TRUE( model.setViewNumber( XMLFields::getFieldAttributeName( &CameraViewDef::_pitch ), 30.0f ) );
    SW_EXPECT_NEAR( 30.0f, model.getCatalog().getAt( Util::kBare )._view._pitch.degrees(), Util::kTolerance );
    SW_EXPECT_NEAR( 4.0f, model.getCatalog().getAt( Util::kBare )._view._distance, Util::kTolerance );
    SW_REQUIRE_TRUE( model.setViewHeight( 2.0f ) );
    SW_EXPECT_NEAR( 2.0f, model.getCatalog().getAt( Util::kBare )._view._offset._y, Util::kTolerance );
}

/** @brief [CameraPresetViewModelTest] 기준 키를 미리보기 대상(1.8 m)의 절반으로 적으면 피벗 높이와 거리가 두 배가 된다 */
SW_TEST_CASE( CameraPresetViewModelTest, ReferenceHeightScalesThePreview )
{
    using Util = CameraPresetViewModelTestUtil;
    const float2 imageSize{ 1280.0f, 720.0f };
    CommandStack          modelStack{ Util::kStackLimit };
    CameraPresetViewModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( Util::kPresetXML ) );
    SW_REQUIRE_TRUE( model.setViewNumber( XMLFields::getFieldAttributeName( &CameraViewDef::_referenceHeight ), 0.9f ) );
    CameraPresetViewModel::ViewportPose pose;
    SW_REQUIRE_TRUE( model.takeViewportPose( imageSize, pose ) );
    SW_EXPECT_NEAR( Util::kFocusHeight + 3.0f, pose._position._y, 1.0e-2f );
    SW_EXPECT_NEAR( 400.0f, Util::computeRangeSquared( pose ), 1.0e-1f );
}

/** @brief [CameraPresetViewModelTest] 고치지 않고 Enter 만 친 칸(보인 자리로 잘린 값)은 편집이 아니고, 다른 값은 편집이다 */
SW_TEST_CASE( CameraPresetViewModelTest, EnterWithoutTypingIsNotAnEdit )
{
    constexpr int32 kDecimalCount = 3;
    SW_EXPECT_FALSE( CameraPresetViewModel::isNewEntry( 1.5f, 1.5f, kDecimalCount ) );
    SW_EXPECT_FALSE( CameraPresetViewModel::isNewEntry( 0.123f, 0.12345f, kDecimalCount ) );
    SW_EXPECT_FALSE( CameraPresetViewModel::isNewEntry( 0.062f, 0.0625f, kDecimalCount ) ); // printf 는 가운데 값을 짝수로 맞춘다
    SW_EXPECT_TRUE( CameraPresetViewModel::isNewEntry( 0.124f, 0.12345f, kDecimalCount ) );
    SW_EXPECT_TRUE( CameraPresetViewModel::isNewEntry( 2.0f, 1.5f, kDecimalCount ) );
}

SW_TEST_FILE_END()
