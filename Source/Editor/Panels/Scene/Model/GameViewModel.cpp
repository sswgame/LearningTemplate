#include "pch.h"

#include "Editor/Panels/Scene/Model/GameViewModel.h"

#include "Core/Math/MathUtil.h"

#include "DevTools/Client/DebugDraw/DebugDrawCanvasUtil.h"

#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Workspace/EditorContext.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"
#include "Editor/Viewport/ViewportInputOverlay.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/RawInputEvent.h"
#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Renderer/Frame/FrameRenderer.h"
#include "Engine/Scene/Scene.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 보조 창에서 게임으로 넘기는 단추입니다(에디터 단추와 게임 단추의 짝). 순서가 `_forwardedButtonMask` 의 비트다. */
        struct ForwardedButton
        {
            EditorMouseButton _editorButton;
            MouseButton       _button;
        };
        constexpr ForwardedButton kForwardedButtons[] = {
            {  EditorMouseButton::Left,   MouseButton::Left},
            { EditorMouseButton::Right,  MouseButton::Right},
            {EditorMouseButton::Middle, MouseButton::Middle}
        };
    } // namespace

    GameViewModel::GameViewModel()
        : _aspect{ EditorGameViewAspect::Free }
        , _bNoCameraHintShown{ SW_FALSE }
        , _forwardedButtonMask{ 0 }
        , _keyForwarder{}
        , _inputOverlayState{}
    {
    }

    void GameViewModel::refreshNoCameraHint()
    {
        Scene*                 pScene      = editor::getActiveScene();
        const CameraComponent* pGameCamera = pScene != nullptr ? pScene->getActiveGameCamera() : nullptr;
        _bNoCameraHintShown                = CameraRegistry::isUsableCamera( pGameCamera ) == false;
    }

    void GameViewModel::forwardDetachedKeyboard( bool bForward, const vector<RawInputEvent>& listEvent )
    {
        InputSubsystem& input = editor::getSubsystem<InputSubsystem>();
        // 포커스를 잃었거나 패널을 주 창에 되돌렸으면 누른 채 남은 키를 놓는다(`DetachedKeyForwarder`).
        _keyForwarder.forward( bForward, listEvent, [&input]( const RawInputEvent& event )
        { return input.postRawEvent( event ); } );
    }

    void GameViewModel::forwardDetachedPointer( bool bDetached, bool bHovered, const EditorPointerState& pointer, float2 mainViewportPos )
    {
        if ( bDetached == false && _forwardedButtonMask == 0 )
            return; // 주 창에 있으면 주 창의 메시지가 게임으로 간다(`ImGuiEditor::processEvent`)
        InputSubsystem& input    = editor::getSubsystem<InputSubsystem>();
        const int32     x        = static_cast<int32>( MathUtil::round( pointer._position._x - mainViewportPos._x ) );
        const int32     y        = static_cast<int32>( MathUtil::round( pointer._position._y - mainViewportPos._y ) );
        const bool      bForward = bDetached && bHovered;
        if ( bForward && ( pointer._delta._x != 0.0f || pointer._delta._y != 0.0f ) )
            (void)input.postRawEvent( RawInputEvent::makeMouseMove( x, y ) ); // 큐가 차면 이 프레임의 이동만 잃는다 — 다음 이동이 위치를 다시 준다
        for ( uint32 index = 0; index < static_cast<uint32>( SW_COUNT_OF( kForwardedButtons ) ); ++index )
        {
            const ForwardedButton& button       = kForwardedButtons[index];
            const uint8            bit          = static_cast<uint8>( 1u << index );
            const bool             bPressedHere = bForward && pointer.wasPressed( button._editorButton );
            if ( bPressedHere && input.postRawEvent( RawInputEvent::makeMouseButtonDown( button._button, x, y ) ) )
                _forwardedButtonMask = static_cast<uint8>( _forwardedButtonMask | bit );
            // 뗌은 넣은 누름의 짝이면 패널 밖이어도 넣는다 — 안 넣으면 게임에서 단추가 눌린 채 남는다.
            const bool bReleasedForwarded = ( _forwardedButtonMask & bit ) != 0 && pointer.wasReleased( button._editorButton );
            if ( bReleasedForwarded && input.postRawEvent( RawInputEvent::makeMouseButtonUp( button._button, x, y ) ) )
                _forwardedButtonMask = static_cast<uint8>( _forwardedButtonMask & ~bit );
        }
        if ( bForward && pointer._wheel != 0.0f )
            (void)input.postRawEvent( RawInputEvent::makeMouseWheel( pointer._wheel ) );
    }

    void GameViewModel::setDebugDrawShown( bool bShown )
    {
        DebugDrawCanvasUtil::setGameViewOverlayEnabled( bShown );
        EditorContext&                 editorContext = editor::getSubsystem<EditorContext>();
        const utf8*                    pCommand      = bShown ? "gv_debugDrawGameView 1" : "gv_debugDrawGameView 0";
        EditorNetPlaySessionSubsystem& session       = editorContext.getSubsystem<EditorNetPlaySessionSubsystem>();
        for ( int32 processIndex = 0; processIndex < session.getProcessCount(); ++processIndex )
        {
            (void)session.sendProcessCommand( processIndex, pCommand ); // 끝난 프로세스는 false — 받을 쪽이 없다
        }
    }

    RHITextureHandle GameViewModel::findDevOverlayTexture()
    {
        AssetManager* const    pAssets  = editor::findSubsystem<AssetManager>();
        const Texture2D* const pTexture = pAssets != nullptr ? pAssets->getAssetCache<TextureCache>().find( CanvasFrameData::kDevOverlayTargetPath ) : nullptr;
        return pTexture != nullptr && pTexture->isRHIValid() ? pTexture->getHandle() : RHITextureHandle{ 0 };
    }

    bool GameViewModel::readGameCursorShape( CursorShape& outShape )
    {
        const InputSubsystem* const pInput = editor::findSubsystem<InputSubsystem>();
        if ( pInput == nullptr )
            return false;
        outShape = pInput->getCursorShape();
        return true;
    }

    ViewportInputOverlay* GameViewModel::findInputOverlay()
    {
        ViewportInputOverlaySubsystem* const pOverlay = editor::findSubsystem<ViewportInputOverlaySubsystem>();
        return pOverlay != nullptr ? &pOverlay->_overlay : nullptr;
    }
    const ViewportInputOverlayState* GameViewModel::gatherInputOverlay( const ViewportInputOverlay& overlay )
    {
        const InputSubsystem* const pInput = editor::findSubsystem<InputSubsystem>();
        if ( pInput == nullptr || overlay._bEnabled == SW_FALSE )
            return nullptr;
        ViewportInputOverlayState::gather( *pInput, overlay._bShowCommandHistory == SW_TRUE, _inputOverlayState );
        return &_inputOverlayState;
    }

    bool GameViewModel::findCameraPosition( float3& outPosition )
    {
        const Scene*           pScene  = editor::getActiveScene();
        const CameraComponent* pCamera = pScene != nullptr ? pScene->getActiveGameCamera() : nullptr;
        if ( pCamera == nullptr )
            return false;
        outPosition = pCamera->getWorldPosition();
        return true;
    }

    bool GameViewModel::findViewMode( RenderViewMode& outMode )
    {
        const FrameRenderer* pRenderer = editor::findSubsystem<FrameRenderer>();
        if ( pRenderer == nullptr ) // 필수 서비스: 없으면 버그
        {
            SW_LOG_ERROR_ID( "GameViewModel.ViewModeFrameRenderer", "[Scenario] view mode watch: FrameRenderer is missing" );
            return false;
        }
        outMode = pRenderer->getViewMode();
        return true;
    }
} // namespace sw::editor
