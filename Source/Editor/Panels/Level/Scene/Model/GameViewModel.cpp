#include "pch.h"

#include "Editor/Panels/Level/Scene/Model/GameViewModel.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Client/DebugDraw/DebugDrawCanvasOverlay.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"
#include "Editor/Shell/Input/Model/EditorShortcutMap.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Scene/Scene.h"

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
        Scene*                 pScene      = editor::EditorSceneUtil::getActiveScene();
        const CameraComponent* pGameCamera = pScene != nullptr ? pScene->getActiveGameCamera() : nullptr;
        _bNoCameraHintShown                = CameraRegistry::isUsableCamera( pGameCamera ) == false;
    }

    void GameViewModel::forwardDetachedKeyboard( bool bForward, const vector<RawInputEvent>& events )
    {
        InputSubsystem& input = editor::EditorSubsystem::getSubsystem<InputSubsystem>();
        // 포커스를 잃었거나 패널을 주 창에 되돌렸으면 누른 채 남은 키를 놓는다(`HeldKeyForwarder`).
        _keyForwarder.forward( bForward, events, [&input]( const RawInputEvent& event )
        { return input.postRawEvent( event ); } );
    }

    void GameViewModel::forwardDetachedPointer( bool bDetached, bool bHovered, const EditorPointerState& pointer, float2 mainViewportPosition )
    {
        if ( bDetached == false && _forwardedButtonMask == 0 )
            return; // 주 창에 있으면 주 창의 메시지가 게임으로 간다(`ImGuiEditor::processEvent`)
        InputSubsystem& input    = editor::EditorSubsystem::getSubsystem<InputSubsystem>();
        const int32     x        = MathUtil::roundToInt<int32>( pointer._position._x - mainViewportPosition._x );
        const int32     y        = MathUtil::roundToInt<int32>( pointer._position._y - mainViewportPosition._y );
        const bool      bForward = bDetached && bHovered;
        const bool      bMoved   = pointer._delta._x != 0.0f || pointer._delta._y != 0.0f;
        if ( bForward && bMoved )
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
        DebugDrawCanvasOverlay::setGameViewOverlayEnabled( bShown );
        StringBuilder<constant::buffer::kMax64> command;
        command.appendFormat( "%# %#", SW_GLOBAL_VARIABLE_NAME( gv_debugDrawGameView ), bShown ? 1 : 0 );
        EditorNetPlaySessionSubsystem& session = editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>();
        for ( int32 processIndex = 0; processIndex < session.getProcessCount(); ++processIndex )
        {
            (void)session.sendProcessCommand( processIndex, command.view() ); // 끝난 프로세스는 false — 받을 쪽이 없다
        }
    }

    RHITextureHandle GameViewModel::findDevOverlayTexture()
    {
        const TextureCache* const pTextures = AssetManager::findAssetCache<TextureCache>( editor::EditorSubsystem::findSubsystem<AssetManager>() );
        const Texture2D* const    pTexture  = pTextures != nullptr ? pTextures->find( CanvasFrameData::kDevOverlayTargetPath ) : nullptr;
        return pTexture != nullptr && pTexture->isRHIValid() ? pTexture->getHandle() : RHITextureHandle{ 0 };
    }

    bool GameViewModel::tryGetGameCursorShape( CursorShape& outShape )
    {
        const InputSubsystem* const pInput = editor::EditorSubsystem::findSubsystem<InputSubsystem>();
        if ( pInput == nullptr )
            return false;
        outShape = pInput->getCursorShape();
        return true;
    }

    ViewportInputOverlayConfig* GameViewModel::findInputOverlay()
    {
        ViewportInputOverlaySubsystem* const pOverlay = editor::EditorSubsystem::findSubsystem<ViewportInputOverlaySubsystem>();
        return pOverlay != nullptr ? &pOverlay->_config : nullptr;
    }
    const ViewportInputOverlayState* GameViewModel::gatherInputOverlay( const ViewportInputOverlayConfig& config )
    {
        const InputSubsystem* const pInput = editor::EditorSubsystem::findSubsystem<InputSubsystem>();
        if ( pInput == nullptr || config._bEnabled == SW_FALSE )
            return nullptr;
        ViewportInputOverlayState::gather( *pInput, config._bShowCommandHistory == SW_TRUE, _inputOverlayState );
        return &_inputOverlayState;
    }

    bool GameViewModel::tryGetCameraPosition( float3& outPosition )
    {
        const Scene*           pScene  = editor::EditorSceneUtil::getActiveScene();
        const CameraComponent* pCamera = pScene != nullptr ? pScene->getActiveGameCamera() : nullptr;
        if ( pCamera == nullptr )
            return false;
        outPosition = pCamera->getWorldPosition();
        return true;
    }
} // namespace sw::editor
