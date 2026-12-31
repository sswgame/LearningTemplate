#include "pch.h"

#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/Backend/Model/EditorDrawReleaseQueue.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/View/FrameViewports.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"

namespace sw::editor
{
    namespace
    {
        struct EditorRenderViewSubsystemInternal
        {
            /** @brief 타깃이 놓은 경로 @p path 의 렌더 타깃 선언을 지우고 경로를 비웁니다. 경로는 타깃 · 크기마다 새것이라 지우지 않으면 선언 표가 크기를 바꿀 때마다 자란다. */
            static void removeDeclaration( string& path )
            {
                if ( path.empty() )
                    return;
                editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<TextureCache>().removeRenderTargetDeclaration( path );
                path = string{};
            }

            /** @brief 타깃의 지금 값을 뜹니다. */
            static EditorRenderViewSubsystem::ViewTargetState capture( const EditorViewTarget& target )
            {
                EditorRenderViewSubsystem::ViewTargetState state;
                state._pTextureID      = target._pTextureID;
                state._renderTarget    = target._renderTarget;
                state._width           = target._width;
                state._height          = target._height;
                state._requestedWidth  = target.getRequestedWidth();
                state._requestedHeight = target.getRequestedHeight();
                return state;
            }

            /** @brief 마지막으로 넘긴 UI 프레임에 준비 단계만 한 패널이 있으면 기다림입니다(자동화 차단기 `EditorPanelPreparation`). */
            static AutomationReadiness getPanelPreparationReadiness()
            {
                const EditorRenderViewSubsystem* pRenderView = EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>(); // 선택: 편집기를 켜지 않은 실행에는 없다
                if ( pRenderView == nullptr )
                    return AutomationReadiness::notApplicable();
                return pRenderView->getPublishedUIFrame()._bPreparingContent == SW_TRUE ? AutomationReadiness::waiting( 0, "an editor panel is still preparing its document or preview scene" ) : AutomationReadiness::ready();
            }
        };
    } // namespace

    static_assert( kMaxEditorPreviewView == kMaxPreviewSceneView, "에디터가 한 프레임에 받는 미리보기 뷰 수는 호스트가 받는 수와 같아야 한다" );

    void EditorRenderViewSubsystem::publishUIFrame( uint32 uiRedrawReasons )
    {
        _uiFrame._redrawReasons = uiRedrawReasons;
        scoped_lock<mutex> lock{ _publishedMutex };
        _publishedFrame = _uiFrame;
    }

    EditorRenderViewSubsystem::UIFrameOutput EditorRenderViewSubsystem::getPublishedUIFrame() const
    {
        scoped_lock<mutex> lock{ _publishedMutex };
        return _publishedFrame;
    }

    void EditorRenderViewSubsystem::shutdownSubsystem()
    {
        destroyViewTargets();
        _pRenderer     = nullptr;
        _uiTextureSink = UITextureSink{};
        _pRHIDevice    = nullptr;
    }

    void EditorRenderViewSubsystem::resetToFreshEditor()
    {
        // 앞 단계의 크기 · 그린 뷰 표시 · 미리보기 눈이 다음 단계의 첫 프레임에 남지 않게 한다. 장치 · 백엔드는 셸의 것이라 둔다.
        destroyViewTargets();
        _uiTargets   = TargetSnapshot{};
        _uiFrame     = UIFrameOutput{};
        _focusedView = EditorViewType::Game;
        _listPendingScreenshot.clear();
        {
            scoped_lock<mutex> lock{ _targetStatesMutex };
            _publishedTargets = TargetSnapshot{};
        }
        {
            scoped_lock<mutex> lock{ _publishedMutex };
            _publishedFrame = UIFrameOutput{};
        }
        _bGameInputFocusedLastFrame = SW_FALSE;
        _bPreviewOverflowLogged     = SW_FALSE;
    }

    void EditorRenderViewSubsystem::clearViewDrawnMarks()
    {
        // UI 프레임 시작 — 그리기 표시를 지우고, 게임 스레드가 넘긴 타깃 값(받은 렌더 텍스처 · 요청한 크기)을 이번 프레임 값으로 받는다.
        {
            scoped_lock<mutex> lock{ _targetStatesMutex };
            _uiTargets = _publishedTargets;
        }
        for ( UIFrameOutput::ViewMark& mark : _uiFrame._arrView )
        {
            mark._bDrawn = SW_FALSE;
        }
        _uiFrame._previewCount        = 0;
        _uiFrame._bAnimationRequested = SW_FALSE;
        _uiFrame._bPreparingContent   = SW_FALSE;
    }

    void EditorRenderViewSubsystem::markViewDrawn( EditorViewType type, const float2& imageClientPosition )
    {
        UIFrameOutput::ViewMark& mark = _uiFrame._arrView[type];
        mark._windowX                 = MathUtil::roundToInt<int32>( imageClientPosition._x );
        mark._windowY                 = MathUtil::roundToInt<int32>( imageClientPosition._y );
        mark._bDrawn                  = SW_TRUE;
    }

    void EditorRenderViewSubsystem::destroyViewTargets()
    {
        for ( const EditorViewType type : EnumRange<EditorViewType>{} )
        {
            destroyTarget( _arrViewTarget[type] );
        }
        for ( EditorPreviewViewTarget& preview : _listPreviewTarget )
        {
            destroyTarget( preview._target );
        }
        _listPreviewTarget.clear();
    }

    void EditorRenderViewSubsystem::ensureViewTargetSize( EditorViewType type, uint32 width, uint32 height )
    {
        ensureTargetSize( _arrViewTarget[type], width, height );
    }

    const EditorRenderViewSubsystem::PreviewTargetState* EditorRenderViewSubsystem::findUIPreviewTargetState( uint32 id ) const
    {
        return VectorUtil::findBy<&PreviewTargetState::_id>( _uiTargets._listPreview, id );
    }

    void EditorRenderViewSubsystem::applyReadyAndPublishTargets()
    {
        TargetSnapshot& states = _gameTargets;
        states._listPreview.clear();
        for ( const EditorViewType type : EnumRange<EditorViewType>{} )
        {
            applyIfReady( _arrViewTarget[type] );
            states._arrView[type] = EditorRenderViewSubsystemInternal::capture( _arrViewTarget[type] );
        }
        for ( EditorPreviewViewTarget& preview : _listPreviewTarget )
        {
            applyIfReady( preview._target );
            states._listPreview.push_back( PreviewTargetState{ EditorRenderViewSubsystemInternal::capture( preview._target ), preview._id } );
        }
        scoped_lock<mutex> lock{ _targetStatesMutex };
        _publishedTargets = states; // 복사 대입이라 게시 쪽 저장 공간도 다시 쓴다
    }

    void EditorRenderViewSubsystem::freePreviewTarget( uint32 id )
    {
        for ( size_t index = 0; index < _listPreviewTarget.size(); ++index )
        {
            if ( _listPreviewTarget[index]._id != id )
                continue;
            destroyTarget( _listPreviewTarget[index]._target );
            VectorUtil::removeAt( _listPreviewTarget, index );
            return;
        }
    }

    void EditorRenderViewSubsystem::ensurePreviewTargetSize( uint32 id, uint32 width, uint32 height )
    {
        if ( id == 0 )
            return;
        EditorPreviewViewTarget* pPreview = findPreviewTargetMutable( id );
        if ( pPreview == nullptr )
        {
            EditorPreviewViewTarget created;
            created._id = id;
            _listPreviewTarget.push_back( created );
            pPreview = &_listPreviewTarget.back();
        }
        ensureTargetSize( pPreview->_target, width, height );
    }

    const EditorPreviewViewTarget* EditorRenderViewSubsystem::findPreviewTarget( uint32 id ) const
    {
        return VectorUtil::findBy<&EditorPreviewViewTarget::_id>( _listPreviewTarget, id );
    }

    EditorPreviewViewTarget* EditorRenderViewSubsystem::findPreviewTargetMutable( uint32 id )
    {
        return VectorUtil::findBy<&EditorPreviewViewTarget::_id>( _listPreviewTarget, id );
    }

    void EditorRenderViewSubsystem::submitPreviewView( uint32 id, SceneKey sceneKey, const float4x4& viewProj, const float3& cameraPosition, bool bBloom )
    {
        if ( id == 0 )
            return;
        requestAnimationFrame(); // 보인 미리보기 씬은 이번 프레임에 틱한다(`ScenePreviewTick::WhenDrawn`) — 그 움직임을 그리려면 다음 프레임이 곧 와야 한다
        if ( _uiFrame._previewCount >= kMaxPreviewSceneView )
        {
            if ( _bPreviewOverflowLogged == SW_FALSE )
                SW_LOG_ERROR_ID( "EditorRenderViewSubsystem.PreviewViewOverflow", "More than %# preview views were shown in one frame - the rest are not drawn", kMaxPreviewSceneView );
            _bPreviewOverflowLogged = SW_TRUE;
            return;
        }
        UIFrameOutput::PreviewRequest& submit = _uiFrame._arrPreview[_uiFrame._previewCount++];
        submit._id                            = id;
        submit._sceneKey                      = sceneKey;
        submit._viewProj                      = viewProj;
        submit._cameraPosition                = cameraPosition;
        submit._bBloom                        = bBloom ? SW_TRUE : SW_FALSE;
    }

    uint32 EditorRenderViewSubsystem::collectSceneViews( const UIFrameOutput& frame, PreviewSceneView* pOutView, uint32 capacity ) const
    {
        uint32 count = 0;
        for ( uint32 submitIndex = 0; submitIndex < frame._previewCount && count < capacity; ++submitIndex )
        {
            const UIFrameOutput::PreviewRequest& submit   = frame._arrPreview[submitIndex];
            const EditorPreviewViewTarget* const pPreview = findPreviewTarget( submit._id ); // 넘긴 뒤 창이 닫혔으면 없다
            const bool                           bVisible = pPreview != nullptr && pPreview->_target._renderTarget != nullptr;
            if ( bVisible == false )
                continue;
            PreviewSceneView& view     = pOutView[count];
            view                       = PreviewSceneView{};
            view._sceneKey             = submit._sceneKey;
            view._viewProj             = submit._viewProj;
            view._cameraPosition       = submit._cameraPosition;
            view._settings._bBloom     = submit._bBloom;
            view._target._renderTarget = pPreview->_target._renderTarget;
            view._target._width        = pPreview->_target._width;
            view._target._height       = pPreview->_target._height;
            ++count;
        }
        return count;
    }

    void* EditorRenderViewSubsystem::registerUITexture( RHITextureHandle texture, RenderTargetColorSpace renderTargetSpace )
    {
        return _uiTextureSink.isBound() ? _uiTextureSink._registerTexture( texture, renderTargetSpace ) : nullptr;
    }

    void EditorRenderViewSubsystem::unregisterUITexture( void* pTextureID )
    {
        if ( pTextureID != nullptr && _uiTextureSink.isBound() )
            _uiTextureSink._unregisterTexture( pTextureID );
    }

    void EditorRenderViewSubsystem::retireAfterDrawn( TextureHandle& texture )
    {
        // 마지막 참조가 사라지면 엔진이 GPU 자원을 놓는다. 그릴 쪽(렌더러 백엔드)이 없으면 지금 놓는다.
        if ( texture.isValid() && _uiTextureSink.isBound() )
        {
            sw::shared_ptr<TextureHandle> pHold = sw::make_shared<TextureHandle>( std::move( texture ) );
            _uiTextureSink._pDrawReleaseQueue->enqueue( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [pHold]()
            { *pHold = TextureHandle{}; } ) );
        }
        texture = TextureHandle{};
    }

    void EditorRenderViewSubsystem::releaseCurrent( EditorViewTarget& view )
    {
        if ( view._pTextureID != nullptr && _uiTextureSink.isBound() )
        {
            unregisterUITexture( view._pTextureID );
            view._pTextureID = nullptr;
        }
        // 줄 서 있는 패킷이 이 렌더 타깃에 그리고, 이미 낸 draw 스냅샷이 그것을 샘플링한다 — 참조(로드 핸들)는 그 프레임들 뒤에 놓는다.
        retireAfterDrawn( view._texture );
        EditorRenderViewSubsystemInternal::removeDeclaration( view._texturePath ); // 엔트리는 놓은 핸들이 마지막 프레임까지 지킨다. 선언은 새로 만들 때만 읽힌다
        view._renderTarget = nullptr;
        view._width        = 0;
        view._height       = 0;
    }

    void EditorRenderViewSubsystem::destroyTarget( EditorViewTarget& view )
    {
        releaseCurrent( view );
        view._pendingTexture = TextureHandle{}; // 아무도 그리지 않았다 — 바로 놓는다
        EditorRenderViewSubsystemInternal::removeDeclaration( view._pendingPath );
        view._pendingWidth  = 0;
        view._pendingHeight = 0;
    }

    void EditorRenderViewSubsystem::ensureTargetSize( EditorViewTarget& view, uint32 width, uint32 height )
    {
        const bool bEmptySize = width == 0 || height == 0;
        if ( bEmptySize || _pRHIDevice == nullptr )
            return;
        const bool bAlreadyRequested = width == view.getRequestedWidth() && height == view.getRequestedHeight() && ( view._texture.isValid() || view._pendingTexture.isValid() );
        if ( bAlreadyRequested == false )
        {
            // 새 크기는 바꾸는 중인 칸에 요청한다 — 지금 타깃은 새 것이 준비될 때까지 그대로 그린다.
            TextureCache& textures = editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
            view._pendingTexture   = TextureHandle{}; // 준비되기 전에 크기가 또 바뀌었다 — 앞 요청은 아무도 그리지 않았다
            EditorRenderViewSubsystemInternal::removeDeclaration( view._pendingPath );
            StringBuilder<constant::buffer::kMax256> pendingPathBuilder;
            pendingPathBuilder.appendFormat( "%#editor/view%#", TextureCache::kRenderTargetPrefix, _targetSerialAllocator.allocate() );
            view._pendingPath = pendingPathBuilder.toString();
            textures.getRenderTargetDeclarationSink().declareRenderTarget( view._pendingPath, width, height, RenderTargetColorSpace::DisplaySignal ); // 호스트 출력이라 화면처럼 부호화된다
            view._pendingTexture = textures.request( view._pendingPath, TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream );
            view._pendingWidth   = width;
            view._pendingHeight  = height;
            if ( view._pendingTexture.isValid() == false )
                SW_LOG_ERROR_ID( "EditorRenderViewSubsystem.RequestFailed", "View target %#x%# could not be requested ('%#')", width, height, view._pendingPath.c_str() );
        }
        applyIfReady( view );
    }

    void EditorRenderViewSubsystem::applyIfReady( EditorViewTarget& view )
    {
        if ( view._pendingTexture.isReady() == false )
            return; // 바꿀 것이 없거나, 엔진이 아직 올리지 않았다(다음 프레임에 다시 본다)
        const Texture2D* pTexture = editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<TextureCache>().find( view._pendingPath );
        if ( pTexture == nullptr || pTexture->isRHIValid() == false )
            return;
        releaseCurrent( view );
        view._texture        = std::move( view._pendingTexture );
        view._texturePath    = std::move( view._pendingPath );
        view._width          = view._pendingWidth;
        view._height         = view._pendingHeight;
        view._pendingTexture = TextureHandle{};
        view._pendingPath    = string{};
        view._renderTarget   = pTexture->getHandle();
        view._pTextureID     = registerUITexture( view._renderTarget, pTexture->getRenderTargetColorSpace() );
    }

    SW_EDITOR_SUBSYSTEM( EditorRenderViewSubsystem );
} // namespace sw::editor

namespace sw
{
    SW_STATIC_REGISTRATION( AutomationBlocker, editorPanelPreparation, "EditorPanelPreparation", &editor::EditorRenderViewSubsystemInternal::getPanelPreparationReadiness, AutomationBlockScope::Finish );
} // namespace sw
