/**
 * @file TestEditorUIFrameOutput.cpp
 * @brief UI → 게임 값 묶음 계약(`EditorRenderViewSubsystem::UIFrameOutput`)을 봅니다 — UI 프레임이 쓴 값은 프레임 끝의 넘김(`publishUIFrame`) 뒤에만 게임 스레드 쪽(`getPublishedUIFrame`)에 보이고,
 *        다음 UI 프레임이 쓰는 중인 값은 다음 넘김까지 보이지 않는다.
 * @details 서브시스템은 지역 객체로 만든다. 렌더 타깃 선언 테스트만 에디터 범위의 텍스처 캐시에 가짜 장치를 잠시 건다(텍스처는 올리지 않는다).
 */
#include "pch.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Graphics/View/FrameViewports.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Texture/FakeBindlessFactory.h"
#include "Unit/Engine/Rendering/Graphics/Texture/TextureCacheTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorUIFrameOutput )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorRenderViewSubsystemTestAccess @brief `EditorRenderViewSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorRenderViewSubsystemTestAccess
    {
        static constexpr const utf8* kFindPreviewTarget = "findPreviewTarget";

        static const EditorPreviewViewTarget* findPreviewTarget( const EditorRenderViewSubsystem& self, uint32 id ) { return test::ReflectedMethod<const EditorPreviewViewTarget*( uint32 )>::call( self, kFindPreviewTarget, id ); }
    };
} // namespace

/**
 * @brief [EditorUIFrameOutputTest] UI 프레임이 쓴 그린 뷰 · 자리 · 초점 · 다시 그릴 까닭은 넘긴 뒤에만 게임 쪽에 보이고, 다음 UI 프레임의 쓰기는 다음 넘김까지 숨는다
 */
SW_TEST_CASE( EditorUIFrameOutputTest, PublishedOnlyAtFrameEnd )
{
    EditorRenderViewSubsystem views;

    // UI 프레임 1 — 패널이 게임 뷰를 그리고 초점을 알린다. 넘기기 전에는 게임 쪽에 없다.
    views.beginFrameFocus();
    views.clearViewDrawnMarks();
    views.markViewDrawn( EditorViewType::Game, float2{ 12.4f, 30.6f } );
    views.setGameViewFocused( true );
    views.setGameViewHovered( true );
    SW_EXPECT_TRUE( views.wasViewDrawn( EditorViewType::Game ) ); // UI 쪽은 그리는 중인 묶음을 읽는다
    SW_EXPECT_FALSE( views.getPublishedUIFrame().wasViewDrawn( EditorViewType::Game ) );
    SW_EXPECT_FALSE( views.isViewRequested( EditorViewType::Game ) );

    views.publishUIFrame( 0x5u );
    const EditorRenderViewSubsystem::UIFrameOutput first = views.getPublishedUIFrame();
    SW_EXPECT_TRUE( first.wasViewDrawn( EditorViewType::Game ) );
    SW_EXPECT_EQUAL( 12, first._arrView[EditorViewType::Game]._windowX );
    SW_EXPECT_EQUAL( 31, first._arrView[EditorViewType::Game]._windowY );
    SW_EXPECT_TRUE( first._bGameViewFocused == SW_TRUE );
    SW_EXPECT_TRUE( first._bGameViewHovered == SW_TRUE );
    SW_EXPECT_EQUAL( 0x5u, first._redrawReasons );
    SW_EXPECT_TRUE( views.isViewRequested( EditorViewType::Game ) );
    SW_EXPECT_FALSE( views.isViewRequested( EditorViewType::Scene ) ); // 게임 뷰만 보이면 씬 뷰는 알리지 않는다

    // UI 프레임 2 — 앞 정리가 그리는 중인 묶음을 비우고 씬 뷰만 그린다. 넘기기 전까지 게임 쪽은 프레임 1 그대로다.
    views.beginFrameFocus();
    views.clearViewDrawnMarks();
    views.markViewDrawn( EditorViewType::Scene, float2{ 0.0f, 0.0f } );
    SW_EXPECT_TRUE( views.wasGameInputFocusedLastFrame() );
    SW_EXPECT_FALSE( views.isGameViewFocused() );
    SW_EXPECT_TRUE( views.getPublishedUIFrame().wasViewDrawn( EditorViewType::Game ) );
    SW_EXPECT_TRUE( views.getPublishedUIFrame()._bGameViewFocused == SW_TRUE );

    views.publishUIFrame( 0u );
    const EditorRenderViewSubsystem::UIFrameOutput second = views.getPublishedUIFrame();
    SW_EXPECT_FALSE( second.wasViewDrawn( EditorViewType::Game ) );
    SW_EXPECT_TRUE( second.wasViewDrawn( EditorViewType::Scene ) );
    SW_EXPECT_TRUE( second._bGameViewFocused == SW_FALSE );
    SW_EXPECT_EQUAL( 0u, second._redrawReasons );
}

/**
 * @brief [EditorUIFrameOutputTest] 준비 단계만 한 패널의 표시는 그 프레임에만 실리고 다음 프레임을 청한다 — 자동화의 정지 판정이 "읽는 중" 화면을 정지로 보지 않게 하는 값이다
 */
SW_TEST_CASE( EditorUIFrameOutputTest, PreparationMarkLastsOneFrame )
{
    EditorRenderViewSubsystem views;
    views.clearViewDrawnMarks();
    views.requestPreparationFrame();
    SW_EXPECT_TRUE( views.isAnimationRequested() );
    views.publishUIFrame( 0u );
    SW_EXPECT_TRUE( views.getPublishedUIFrame()._bPreparingContent == SW_TRUE );

    views.clearViewDrawnMarks();
    SW_EXPECT_FALSE( views.isAnimationRequested() );
    views.publishUIFrame( 0u );
    SW_EXPECT_TRUE( views.getPublishedUIFrame()._bPreparingContent == SW_FALSE );
}

/**
 * @brief [EditorUIFrameOutputTest] 두 뷰가 모두 가려지면 씬 뷰를 알린다(호스트가 백버퍼에 그려 UI 밑에 깔리지 않게) — 묶음의 판정(`isViewRequested`)이다
 */
SW_TEST_CASE( EditorUIFrameOutputTest, ViewRequestRule )
{
    EditorRenderViewSubsystem::UIFrameOutput frame;
    SW_EXPECT_TRUE( frame.isViewRequested( EditorViewType::Scene ) );
    SW_EXPECT_FALSE( frame.isViewRequested( EditorViewType::Game ) );
    frame._arrView[EditorViewType::Scene]._bDrawn = SW_TRUE;
    frame._arrView[EditorViewType::Game]._bDrawn  = SW_TRUE;
    SW_EXPECT_TRUE( frame.isViewRequested( EditorViewType::Scene ) );
    SW_EXPECT_TRUE( frame.isViewRequested( EditorViewType::Game ) );
}

/**
 * @brief [EditorUIFrameOutputTest] 미리보기 뷰의 눈은 묶음에 값으로 실리고, id 없는 제출은 싣지 않으며, 한 프레임 상한을 넘으면 버리고 오류를 남긴다
 */
SW_TEST_CASE( EditorUIFrameOutputTest, PreviewSubmitsTravelAsValues )
{
    EditorRenderViewSubsystem views;
    const uint32              targetID = views.allocatePreviewTarget();

    views.clearViewDrawnMarks();
    EditorRenderViewSubsystem::UIFrameOutput::PreviewRequest request;
    request._sceneKey       = SceneKey::makePreview( 7 );
    request._cameraPosition = float3{ 1.0f, 2.0f, 3.0f };
    request._viewMode       = RenderViewMode::Unlit;
    request._bBloom         = SW_FALSE;
    views.submitPreviewView( request ); // id 없음 — 싣지 않는다
    request._id = targetID;
    views.submitPreviewView( request );
    SW_EXPECT_TRUE( views.isAnimationRequested() );
    views.publishUIFrame( 0u );
    const EditorRenderViewSubsystem::UIFrameOutput frame = views.getPublishedUIFrame();
    SW_REQUIRE_EQUAL( 1u, frame._previewCount );
    SW_EXPECT_EQUAL( targetID, frame._arrPreview[0]._id );
    SW_EXPECT_EQUAL( 7u, frame._arrPreview[0]._sceneKey.getPreviewKey() );
    SW_EXPECT_NEAR( 2.0f, frame._arrPreview[0]._cameraPosition._y, 0.0001f );
    SW_EXPECT_TRUE( frame._arrPreview[0]._bBloom == SW_FALSE ); // 뷰의 블룸 끔이 그대로 실린다
    SW_EXPECT_TRUE( frame._arrPreview[0]._viewMode == RenderViewMode::Unlit );

    // 다음 UI 프레임의 앞 정리가 그리는 중인 묶음의 미리보기를 비운다.
    views.clearViewDrawnMarks();
    SW_EXPECT_FALSE( views.isAnimationRequested() );
    SW_EXPECT_LOG( "EditorRenderViewSubsystem.PreviewViewOverflow" );
    for ( uint32 index = 0; index < kMaxPreviewSceneView + 1; ++index )
    {
        views.submitPreviewView( request );
    }
    views.publishUIFrame( 0u );
    SW_EXPECT_EQUAL( kMaxPreviewSceneView, views.getPublishedUIFrame()._previewCount );
}

/**
 * @brief [EditorUIFrameOutputTest] 타깃은 게임 스레드가 가진다 — 게임 쪽에서 만들고 놓은 미리보기 타깃은 게임이 넘긴 뒤 다음 UI 프레임 시작에만 UI 값에 보인다(게임 → UI 값 묶음)
 */
SW_TEST_CASE( EditorUIFrameOutputTest, TargetStatesReachUIAtFrameStart )
{
    EditorRenderViewSubsystem views;
    const uint32              targetID = views.allocatePreviewTarget();
    SW_EXPECT_TRUE( targetID != 0 );
    SW_EXPECT_TRUE( views.allocatePreviewTarget() != targetID ); // 다시 쓰지 않는다

    // 게임 틱 — FitPreviewTarget 의 적용이 슬롯을 만든다(디바이스가 없어 렌더 타깃은 요청하지 않는다). 넘기기 전에는 UI 에 없다.
    views.ensurePreviewTargetSize( targetID, 64, 32 );
    SW_EXPECT_TRUE( EditorRenderViewSubsystemTestAccess::findPreviewTarget( views, targetID ) != nullptr );
    views.clearViewDrawnMarks();
    SW_EXPECT_TRUE( views.findUIPreviewTargetState( targetID ) == nullptr );

    // 게임이 넘기고 다음 UI 프레임이 시작해야 보인다.
    views.applyReadyAndPublishTargets();
    SW_EXPECT_TRUE( views.findUIPreviewTargetState( targetID ) == nullptr ); // 이번 UI 프레임 값은 그대로다
    views.clearViewDrawnMarks();
    SW_EXPECT_TRUE( views.findUIPreviewTargetState( targetID ) != nullptr );

    // FreePreviewTarget 의 적용 뒤에도 같은 길로 사라진다.
    views.freePreviewTarget( targetID );
    SW_EXPECT_TRUE( views.findUIPreviewTargetState( targetID ) != nullptr );
    views.applyReadyAndPublishTargets();
    views.clearViewDrawnMarks();
    SW_EXPECT_TRUE( views.findUIPreviewTargetState( targetID ) == nullptr );
}

/**
 * @brief [EditorUIFrameOutputTest] 새로 띄운 에디터로 되돌리면 앞 단계가 그린 뷰 · 초점 · 미리보기 눈이 UI 쪽에도 게임 쪽에도 남지 않는다
 */
SW_TEST_CASE( EditorUIFrameOutputTest, ResetForgetsDrawnViews )
{
    EditorRenderViewSubsystem views;
    views.markViewDrawn( EditorViewType::Game, float2{ 1.0f, 2.0f } );
    views.setGameViewFocused( true );
    EditorRenderViewSubsystem::UIFrameOutput::PreviewRequest request;
    request._id = views.allocatePreviewTarget();
    views.submitPreviewView( request );
    views.publishUIFrame( 0x5u );
    views.beginFrameFocus();
    SW_REQUIRE_TRUE( views.isViewRequested( EditorViewType::Game ) );
    SW_REQUIRE_TRUE( views.wasGameInputFocusedLastFrame() );

    views.resetToFreshEditor();

    SW_EXPECT_FALSE( views.isViewRequested( EditorViewType::Game ) );
    SW_EXPECT_FALSE( views.wasViewDrawn( EditorViewType::Game ) );
    SW_EXPECT_FALSE( views.wasGameInputFocusedLastFrame() );
    SW_EXPECT_FALSE( views.isAnimationRequested() );
    const EditorRenderViewSubsystem::UIFrameOutput published = views.getPublishedUIFrame();
    SW_EXPECT_EQUAL( 0u, published._previewCount );
    SW_EXPECT_EQUAL( 0u, published._redrawReasons );
    SW_EXPECT_FALSE( published.isGameInputFocused() );
}

/**
 * @brief [EditorRenderViewTargetTest] 미리보기 타깃 크기를 여러 번 바꾸고 놓으면 텍스처 캐시의 렌더 타깃 선언이 처음 수로 돌아온다.
 *        결함이면 크기마다 새 경로(`rendertarget/editor/view<N>`)를 선언만 하고 지우지 않아 도크 크기를 만질 때마다 선언 표가 자랐다
 */
SW_TEST_CASE( EditorRenderViewTargetTest, ResizeAndFreeLeaveNoDeclaration )
{
    test::FakeBindlessFactory device;
    TextureCache&             textures        = editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
    IRHIDevice* const         pPreviousDevice = TextureCacheTestAccess::getBoundDevice( textures );
    textures.linkDevice( &device );
    const size_t declaredBefore =TextureCacheTestAccess::getRenderTargetDeclarationCount( textures );
    {
        EditorRenderViewSubsystem views;
        views.setRHIDevice( &device );
        const uint32 id = views.allocatePreviewTarget();
        views.ensurePreviewTargetSize( id, 8u, 8u );
        views.ensurePreviewTargetSize( id, 16u, 16u ); // 앞 요청이 준비되기 전에 크기가 바뀐다
        views.ensurePreviewTargetSize( id, 24u, 24u );
        SW_EXPECT_EQUAL( declaredBefore + 1u, TextureCacheTestAccess::getRenderTargetDeclarationCount( textures ) );
        views.freePreviewTarget( id );
    }
    const size_t declaredAfter =TextureCacheTestAccess::getRenderTargetDeclarationCount( textures );
    textures.linkDevice( pPreviousDevice );
    SW_EXPECT_EQUAL( declaredBefore, declaredAfter );
}

SW_TEST_FILE_END()
