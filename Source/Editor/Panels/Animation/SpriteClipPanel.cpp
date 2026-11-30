#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/EditorThumbnailCache.h"
#include "Editor/Common/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Panels/Animation/Model/SpriteClipViewModel.h"
#include "Editor/SelfTest/EditorSelfTestInput.h"

#include "Engine/Animation/Sprite/SpriteClipAsset.h"
#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Input/RawInputEvent.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include "sw/config/ConfigConstants.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @brief 프레임 목록 · 이름 붙은 애니메이션 구간 · 선택적 TransformAnimation 키를 편집합니다 (AnimationGraph과 별개)
     * @details 문서는 런타임 타입 `SpriteClipAsset` 하나입니다 — 게임이 읽는 것과 같은 파서 · 같은 구조체를 편집합니다.
     *          문서 상태와 명령은 `SpriteClipViewModel`(Model/, ImGui 없음)이 들고, 이 창은 그리기 · 아틀라스 썸네일 · 문서 dirty · 되돌리기 기록만 맡는다.
     */
    class SpriteClipPanel : public EditorDocumentPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelRegistrySubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "sprite_clip";

        /** @brief 스프라이트 클립 도구를 생성합니다. */
        SpriteClipPanel();

        // ------------------------------------------------------------------------------
        // 1) EditorPanel — 제목/그리기
        // ------------------------------------------------------------------------------
        /** @brief 스프라이트 클립 편집 UI를 그립니다. */
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        /** @brief 포커스한 이미지가 아니라 곁 클립 파일(`SpriteClipViewModel::computeClipPath`)에 쓴다. */
        void collectFilesToSave( vector<DiskPath>& outListPath ) const override;
        /** @brief 아틀라스 이미지를 해제합니다. */
        void shutdown() override;
        /** @brief 문서를 읽었습니다(감시 값이 읽지 않은 창을 거른다). */
        bool isClipDocumentLoaded() const { return isDocumentLoaded(); }
        /** @brief 문서의 프레임 수입니다(감시 값 `Editor.SpriteClipFrameCount`). */
        uint32 getFrameCount() const { return static_cast<uint32>( _model.getFrames().size() ); }
        /** @brief 문서의 이름 붙은 애니메이션 구간 수입니다(감시 값 `Editor.SpriteClipAnimationCount`). */
        uint32 getAnimationCount() const { return static_cast<uint32>( _model.getAnimations().size() ); }
        /** @brief 창의 모델입니다(감시 값이 고른 프레임의 크기를 읽는다). */
        const SpriteClipViewModel& getModel() const { return _model; }

    private:
        /** @brief 아틀라스 경로 입력, 불러오기 · 저장 단추입니다. */
        void drawFileBar();
        /** @brief 프레임 목록과 고른 프레임의 uv · 지속 시간 칸입니다. */
        void drawFrameSection();
        /** @brief 변형 키 목록과 고른 키의 시간 · 위치 · 각도 칸입니다. */
        void drawKeySection();
        /** @brief 이름표 열이 있는 실수 드래그 필드 하나입니다. 손을 떼며 값이 바뀌었으면 편집으로 기록합니다. @p pTooltip 이 nullptr 이면 툴팁이 없습니다. */
        [[nodiscard]] bool drawEditedDragFloat( const utf8* pLabel, float32* pValue, float32 speed, const utf8* pTooltip );
        /** @brief 고른 프레임의 9-슬라이스 픽셀 테두리 칸입니다(유니티 Sprite Border). */
        void drawFrameBorderProperties( SpriteClipFrame& frame );
        /** @brief 고른 구간(없으면 프레임 전체)을 돌려 보는 미리보기입니다(Godot SpriteFrames 의 재생). */
        void   drawPreviewSection();
        string captureDocumentText() const override;
        void   applyDocumentText( string_view text ) override;
        /** @brief 이름 붙은 애니메이션 구간 목록을 그립니다. */
        void drawAnimationSection();
        /**
         * @brief 아틀라스 이미지를 열 · 행 셀로 나눠 보이고, 누른 셀을 고른 프레임의 UV 로 넣습니다(Shift 는 새 프레임으로 더한다).
         * @details 유니티 Sprite Editor 의 Slice by Cell Count 와 같다. 셀 계산은 `SpriteClipViewModel::pickAtlasCell`(`TileGridUtil`).
         */
        void drawAtlasPicker();
        /**
         * @brief 아틀라스 위 끌기입니다 — 고른 프레임의 가장자리 가까이에서 누르면 그 가장자리를, 아니면 새 사각형을 끈다(불규칙 프레임). 문턱 안에서 떼면 셀 고르기입니다.
         * @details 끄는 동안 가장자리는 바로 따라오고(미리보기 · 런타임과 같은 uv), 되돌리기는 뗄 때 한 번 남긴다. 사각형은 뗄 때 프레임이 된다(Shift 는 새 프레임).
         */
        void handleAtlasPointer( const float2& imageMin, float32 side, bool bHovered );
        /** @brief 고른 프레임 가장자리의 화면 자리(자동화 표시 `spriteClip.frameEdge.<left|top|right|bottom>`)를 적고, @p mouse 가 가까운 가장자리를 돌려줍니다. 없으면 비어 있습니다. */
        optional<SpriteFrameEdge> findFrameEdgeNear( const float2& imageMin, float32 side, const float2& mouse ) const;

        /** @brief 문서를 읽어 내용을 채웁니다. 읽음 표시는 기반이 결과로 합니다(`EditorDocumentPanel::reloadDocument`). */
        ToolAssetLoadResult loadDocument( string_view path ) override;

    private:
        SpriteClipViewModel       _model;
        EditorThumbnailCache      _atlasThumbnail;
        float2                    _dragStartUV;     ///< 아틀라스 끌기를 시작한 uv
        optional<SpriteFrameEdge> _dragEdge;        ///< 끄는 가장자리. 비어 있으면 사각형 끌기거나 끌지 않는다
        uint8                     _bAtlasPress : 1; ///< 아틀라스 위에서 눌러 아직 떼지 않았다
        uint8                     _bEdgeMoved  : 1; ///< 이번 끌기에서 가장자리가 옮겨졌다(뗄 때 되돌리기 하나)
    };

    namespace
    {
        struct SpriteClipPanelInternal
        {
            /** @brief 문서를 읽은 열린 스프라이트 클립 창입니다. 닫혔거나 문서가 없으면 nullptr 입니다. */
            [[nodiscard]] static const SpriteClipPanel* findLoadedPanel()
            {
                const SpriteClipPanel* pPanel = EditorPanelRegistrySubsystem::findOpenPanelInEditorScope<SpriteClipPanel>();
                return pPanel != nullptr && pPanel->isClipDocumentLoaded() ? pPanel : nullptr;
            }

            [[nodiscard]] static bool readFrameCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const SpriteClipPanel* pPanel = findLoadedPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getFrameCount() );
                return true;
            }

            /** @brief 고른 프레임의 그림 영역입니다(뒤집힘을 푼 uv). 창 · 프레임이 없으면 false 입니다. */
            [[nodiscard]] static bool findSelectedBounds( const SpriteClipPanel*& outPanel, float4& outBounds )
            {
                outPanel = findLoadedPanel();
                return outPanel != nullptr && outPanel->getModel().findSelectedFrameBounds( outBounds );
            }

            /** @brief 고른 프레임의 폭(아틀라스 픽셀)입니다. 아틀라스 크기를 모르면 uv 폭입니다. */
            [[nodiscard]] static bool readSelectedFrameWidthPixels( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const SpriteClipPanel* pPanel = nullptr;
                float4                 bounds{};
                if ( findSelectedBounds( pPanel, bounds ) == false )
                    return false;
                const float32 atlasWidth = pPanel->getModel().getAtlasPixelSize()._x;
                outValue                 = static_cast<float64>( ( bounds._z - bounds._x ) * ( atlasWidth > 0.0f ? atlasWidth : 1.0f ) );
                return true;
            }

            /** @brief 고른 프레임의 네 가장자리가 모두 아틀라스 픽셀 경계 위면 1 입니다(불규칙 프레임 끌기가 픽셀에 맞췄는지). */
            [[nodiscard]] static bool readSelectedFrameOnPixels( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const SpriteClipPanel* pPanel = nullptr;
                float4                 bounds{};
                if ( findSelectedBounds( pPanel, bounds ) == false )
                    return false;
                const SpriteClipViewModel& model   = pPanel->getModel();
                const bool                 bOnGrid = model.snapToAtlasPixel( bounds._x, CoordinateAxis::X ) == bounds._x && model.snapToAtlasPixel( bounds._z, CoordinateAxis::X ) == bounds._z &&
                                     model.snapToAtlasPixel( bounds._y, CoordinateAxis::Y ) == bounds._y && model.snapToAtlasPixel( bounds._w, CoordinateAxis::Y ) == bounds._w;
                outValue = bOnGrid ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readAnimationCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const SpriteClipPanel* pPanel = findLoadedPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getAnimationCount() );
                return true;
            }
        };
    } // namespace

    SW_EDITOR_PANEL( SpriteClipPanel, SpriteClipPanel::kPanelID, EditorPanelCategory::Tool, 1600 );
    SW_AUTOMATION_WATCH( editorSpriteClipFrameCount, "Editor.SpriteClipFrameCount", "Frames of the document the Sprite Clip window holds (fails while it is closed or has no document)",
                         &SpriteClipPanelInternal::readFrameCount, Simulation );
    SW_AUTOMATION_WATCH( editorSpriteClipSelectedFrameWidth, "Editor.SpriteClipSelectedFrameWidthPx", "Width in atlas pixels of the frame selected in the Sprite Clip window",
                         &SpriteClipPanelInternal::readSelectedFrameWidthPixels, Simulation );
    SW_AUTOMATION_WATCH( editorSpriteClipSelectedFrameOnPixels, "Editor.SpriteClipSelectedFrameOnPixels", "1 when every edge of the selected sprite frame sits on an atlas pixel boundary",
                         &SpriteClipPanelInternal::readSelectedFrameOnPixels, Render );
    SW_AUTOMATION_WATCH( editorSpriteClipAnimationCount, "Editor.SpriteClipAnimationCount", "Named animations of the document the Sprite Clip window holds",
                         &SpriteClipPanelInternal::readAnimationCount, Simulation );

    SpriteClipPanel::SpriteClipPanel()
        : EditorDocumentPanel{ EditorAssetType{ SpriteClipAsset::kAssetType }, EditorDocumentLoadPolicy::OnFocus }
        , _model{}
        , _atlasThumbnail{}
        , _dragStartUV{}
        , _dragEdge{}
        , _bAtlasPress{ SW_FALSE }
        , _bEdgeMoved{ SW_FALSE }
    {
        _model.bindDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델이 낸다(감사 E-16)
    }

    void SpriteClipPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        drawDocumentOpenBar( "spriteClip" );
        _atlasThumbnail.update();

        drawFileBar();
        // 아틀라스가 창의 주 캔버스다(유니티 Sprite Editor · Godot SpriteFrames 처럼 그림 위에서 자르고 고른다) — 프레임 칸보다 위에 둔다.
        drawAtlasPicker();
        drawFrameSection();

        drawAnimationSection();
        drawPreviewSection();

        drawKeySection();

        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    void SpriteClipPanel::drawFileBar()
    {
        fixed_string<constant::buffer::kMax256>& atlasPath = _model.editAtlasPath();
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Atlas" ) );
        if ( EditorWidgets::drawAssetPathField( "##Atlas", atlasPath, "atlas", nullptr, nullptr )._bDeactivatedAfterEdit ) // 콘텐츠 브라우저에서 끌어 놓을 수 있다
            _model.commitAtlasPath();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "AtlasTip" ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Load" ) } ) )
            reloadDocument();
        EditorSelfTestMarks::record( "spriteClip.load" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "LoadTip" ) );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "spriteClip", SW_LOCKEY( "EditorSpriteClip", "SaveTip" ) );
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "SeparateFromAnimationGraph", TextArgumentList().addText( "dirSavedEditor", config::kDirSavedEditor ).addText( "spriteClipDocumentFileName", EditorPaths::kSpriteClipDocumentFileName ) ).c_str() );
    }

    bool SpriteClipPanel::drawEditedDragFloat( const utf8* pLabel, float32* pValue, float32 speed, const utf8* pTooltip )
    {
        // 이름표는 왼쪽 열이다 — ImGui 기본(오른쪽 이름표)은 같은 창의 다른 칸과 줄이 맞지 않았다. 입력을 마칠 때 한 번 기록하므로 칸마다 되돌리기 하나다(묶음 키를 쓰면 다른 프레임의 편집까지 하나로 합쳐졌다).
        EditorWidgets::drawPropertyRowLabel( pLabel );
        {
            const EditorIDScope idScope( pLabel );
            EditorWidgets::dragFloat( SW_WIDGET_ID( "##value" ), pValue, speed );
        }
        const bool bCommitted = ImGui::IsItemDeactivatedAfterEdit();
        if ( pTooltip != nullptr )
            EditorWidgets::drawTooltip( pTooltip );
        return bCommitted; // 다 고쳤으면 부른 쪽이 모델의 확정 연산을 부른다(되돌리기 이름은 모델이 정한다)
    }

    void SpriteClipPanel::drawFrameSection()
    {
        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "FramesUVWHDurationMs" ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "AddFrame" ) } ) )
        {
            _model.addFrame();
        }
        EditorSelfTestMarks::record( "spriteClip.addFrame" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "RemoveFrame" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "RemoveFrame" ) } ) )
            (void)_model.removeSelectedFrame(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorSelfTestMarks::record( "spriteClip.removeFrame" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EditorSpriteClip", "DuplicateFrame" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EditorSpriteClip", "DuplicateFrame" ) } ) )
            (void)_model.duplicateSelectedFrame(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorSelfTestMarks::record( "spriteClip.duplicateFrame" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "DuplicateFrameTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EditorSpriteClip", "MoveFrameEarlier" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EditorSpriteClip", "MoveFrameEarlier" ) } ) )
            (void)_model.moveSelectedFrame( -1 ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "MoveFrameEarlierTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EditorSpriteClip", "MoveFrameLater" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EditorSpriteClip", "MoveFrameLater" ) } ) )
            (void)_model.moveSelectedFrame( 1 ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "MoveFrameLaterTip" ) );

        const int32 frameCount = static_cast<int32>( _model.getFrames().size() );
        for ( int32 frameIndex = 0; frameIndex < frameCount; ++frameIndex )
        {
            const EditorIDScope                    idScope( frameIndex );
            fixed_string<constant::buffer::kMax32> label;
            formatstring( label.data(), label.capacity(), "Frame %#", frameIndex );
            if ( EditorWidgets::drawSelectable( { label.c_str(), _model.getSelectedFrame() == frameIndex } ) )
                _model.selectFrame( frameIndex );
            EditorSelfTestMarks::recordFormat( "spriteClip.frame.%#", frameIndex ); // 시나리오가 프레임을 고른다
        }

        SpriteClipFrame* pFrame = _model.editSelectedFrame();
        if ( pFrame == nullptr )
            return;
        if ( drawEditedDragFloat( "u", &pFrame->_uvRect._x, 0.01f, SW_LOCKEY( "EditorSpriteClip", "FrameUTip" ) ) )
            _model.commitFrameEdit();
        if ( drawEditedDragFloat( "v", &pFrame->_uvRect._y, 0.01f, SW_LOCKEY( "EditorSpriteClip", "FrameVTip" ) ) )
            _model.commitFrameEdit();
        if ( drawEditedDragFloat( "w", &pFrame->_uvRect._z, 0.01f, SW_LOCKEY( "EditorSpriteClip", "FrameWTip" ) ) )
            _model.commitFrameEdit();
        if ( drawEditedDragFloat( "h", &pFrame->_uvRect._w, 0.01f, SW_LOCKEY( "EditorSpriteClip", "FrameHTip" ) ) )
            _model.commitFrameEdit();
        EditorWidgets::drawPropertyRowLabel( "durationMs" );
        EditorWidgets::inputInt( SW_WIDGET_ID( "##durationMs" ), &pFrame->_durationMs );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            _model.commitFrameEdit();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "FrameDurationTip" ) );
        drawFrameBorderProperties( *pFrame );
    }

    void SpriteClipPanel::drawFrameBorderProperties( SpriteClipFrame& frame )
    {
        if ( EditorWidgets::beginAdvancedSection( "##advanced.spriteBorder" ) == false )
            return;
        float2& atlasSize = _model.editAtlasPixelSize();
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorSpriteClip", "AtlasSize" ) );
        EditorWidgets::inputFloat2( SW_WIDGET_ID( "##atlasSize" ), &atlasSize._x, "%.0f" );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            (void)_model.commitAtlasPixelSize(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "AtlasSizeTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorSpriteClip", "Border" ) );
        EditorWidgets::inputFloat4( SW_WIDGET_ID( "##border" ), &frame._borderPixels._x, "%.0f" );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            (void)_model.commitSelectedFrameBorder(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "BorderTip" ) );
    }

    void SpriteClipPanel::drawPreviewSection()
    {
        ImGui::Separator();
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, _model.isPreviewPlaying() ? SW_LOCKEY( "EdText", "StopPreview" ) : SW_LOCKEY( "EdText", "PlayPreview" ) } ) )
            _model.togglePreview();
        EditorSelfTestMarks::record( "spriteClip.preview" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "PreviewTip" ) );
        if ( _model.isPreviewPlaying() )
        {
            _model.advancePreview( ImGui::GetIO().DeltaTime );
            requestAnimationFrame(); // 재생하는 동안 에디터 유휴로 들지 않는다
        }

        const int32 frameIndex = _model.getPreviewFrame();
        void*       pTexture   = _model.hasAtlasPath() ? _atlasThumbnail.findTexture( _model.getAtlasPath() ) : nullptr;
        if ( frameIndex < 0 || pTexture == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSpriteClip", "PreviewEmpty" ) );
            return;
        }
        const float4& uvRect = _model.getFrames()[static_cast<size_t>( frameIndex )]._uvRect;
        const float32 side   = 96.0f * EditorThemeUtil::getDPIScale();
        ImGui::Image( reinterpret_cast<ImTextureID>( pTexture ), ImVec2( side, side ), ImVec2( uvRect._x, uvRect._y ), ImVec2( uvRect._x + uvRect._z, uvRect._y + uvRect._w ) );
    }

    void SpriteClipPanel::drawKeySection()
    {
        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "TransformAnimationKeysOptional" ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdLabel", "AddKey" ) } ) )
        {
            _model.addKey();
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "RemoveKey" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "RemoveKey" ) } ) )
            (void)_model.removeSelectedKey(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)

        const int32 keyCount = static_cast<int32>( _model.getKeys().size() );
        for ( int32 keyIndex = 0; keyIndex < keyCount; ++keyIndex )
        {
            const EditorIDScope                    idScope( 1000 + keyIndex );
            fixed_string<constant::buffer::kMax32> label;
            formatstring( label.data(), label.capacity(), "Key %#", keyIndex );
            if ( EditorWidgets::drawSelectable( { label.c_str(), _model.getSelectedKey() == keyIndex } ) )
                _model.selectKey( keyIndex );
        }

        SpriteClipKey* pKey = _model.editSelectedKey();
        if ( pKey == nullptr )
            return;
        if ( drawEditedDragFloat( "time", &pKey->_time, 0.01f, SW_LOCKEY( "EditorSpriteClip", "KeyTimeTip" ) ) )
            _model.commitKeyEdit();
        if ( drawEditedDragFloat( "x", &pKey->_position._x, 0.1f, nullptr ) )
            _model.commitKeyEdit();
        if ( drawEditedDragFloat( "y", &pKey->_position._y, 0.1f, nullptr ) )
            _model.commitKeyEdit();
        // 키는 각 형식(`Radians`)으로 담고 편집은 도로 한다.
        float32 angleDeg = pKey->_angle.degrees();
        EditorWidgets::drawPropertyRowLabel( "angleDeg" );
        if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##angleDeg" ), &angleDeg, 0.5f ) )
            pKey->_angle = Radians::fromDegrees( angleDeg );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            _model.commitKeyEdit();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "KeyAngleTip" ) );
    }

    ToolAssetLoadResult SpriteClipPanel::loadDocument( string_view path )
    {
        return _model.loadDocument( path );
    }

    void SpriteClipPanel::drawAtlasPicker()
    {
        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "AtlasCellsClickSelectedFrameShiftClickNew" ) );
        EditorWidgets::drawHelpMarker( SW_LOCKEY( "EditorSpriteClip", "AtlasDragTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Columns" ) );
        ImGui::SetNextItemWidth( EditorChrome::measureStepperInput( 4.0f ) );
        EditorWidgets::inputInt( SW_WIDGET_ID( "##Columns" ), &_model.editSliceColumns() );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "SliceColumnsTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Rows" ) );
        ImGui::SetNextItemWidth( EditorChrome::measureStepperInput( 4.0f ) );
        EditorWidgets::inputInt( SW_WIDGET_ID( "##Rows" ), &_model.editSliceRows() );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "SliceRowsTip" ) );
        _model.clampSliceGrid();
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EditorSpriteClip", "AddAllCells" ) } ) )
        {
            _model.addFramesFromGrid();
        }
        EditorSelfTestMarks::record( "spriteClip.addAllCells" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "AddAllCellsTip" ) );

        void* pTexture = _model.hasAtlasPath() ? _atlasThumbnail.findTexture( _model.getAtlasPath() ) : nullptr;
        if ( pTexture == nullptr )
        {
            EditorWidgets::drawEmptyHint( _model.hasAtlasPath() ? SW_LOCKEY( "EditorSpriteClip", "LoadingAtlas" ) : SW_LOCKEY( "EditorSpriteClip", "NoAtlas" ) );
            return;
        }

        const float32 side     = 256.0f * EditorThemeUtil::getDPIScale();
        const ImVec2  imageMin = ImGui::GetCursorScreenPos();
        ImGui::Image( reinterpret_cast<ImTextureID>( pTexture ), ImVec2( side, side ) );
        const bool bHovered = ImGui::IsItemHovered();
        EditorSelfTestMarks::recordRect( "spriteClip.atlas", float2{ imageMin.x, imageMin.y }, float2{ imageMin.x + side, imageMin.y + side } );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "AtlasCellTip" ) );

        // 셀 격자와 고른 프레임 사각형을 이미지 위에 그린다.
        const ImU32 gridColor    = EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "Label" ) );
        ImDrawList* pDrawList    = ImGui::GetWindowDrawList();
        const int32 sliceColumns = _model.getSliceColumns();
        const int32 sliceRows    = _model.getSliceRows();
        for ( int32 column = 1; column < sliceColumns; ++column )
        {
            const float32 x = imageMin.x + side * static_cast<float32>( column ) / static_cast<float32>( sliceColumns );
            pDrawList->AddLine( ImVec2( x, imageMin.y ), ImVec2( x, imageMin.y + side ), gridColor );
        }
        for ( int32 row = 1; row < sliceRows; ++row )
        {
            const float32 y = imageMin.y + side * static_cast<float32>( row ) / static_cast<float32>( sliceRows );
            pDrawList->AddLine( ImVec2( imageMin.x, y ), ImVec2( imageMin.x + side, y ), gridColor );
        }
        if ( const SpriteClipFrame* pFrame = _model.editSelectedFrame(); pFrame != nullptr )
        {
            const float4& uvRect = pFrame->_uvRect;
            pDrawList->AddRect( ImVec2( imageMin.x + uvRect._x * side, imageMin.y + uvRect._y * side ),
                                ImVec2( imageMin.x + ( uvRect._x + uvRect._z ) * side, imageMin.y + ( uvRect._y + uvRect._w ) * side ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) ),
                                0.0f, 0, 2.0f );
        }

        handleAtlasPointer( float2{ imageMin.x, imageMin.y }, side, bHovered );
    }

    optional<SpriteFrameEdge> SpriteClipPanel::findFrameEdgeNear( const float2& imageMin, float32 side, const float2& mouse ) const
    {
        float4 bounds{};
        if ( _model.findSelectedFrameBounds( bounds ) == false )
            return nullopt;
        const float32 left    = imageMin._x + bounds._x * side;
        const float32 top     = imageMin._y + bounds._y * side;
        const float32 right   = imageMin._x + bounds._z * side;
        const float32 bottom  = imageMin._y + bounds._w * side;
        const float32 middleX = ( left + right ) * 0.5f;
        const float32 middleY = ( top + bottom ) * 0.5f;
        // 잡는 폭은 글자 높이의 1/4 이다(DPI 를 따른다). 표시는 가장자리 가운데 작은 사각형이다.
        const float32 reach            = ImGui::GetFontSize() * 0.25f;
        const float2  arrEdgeCenter[4] = {
            float2{   left, middleY},
            float2{middleX,     top},
            float2{  right, middleY},
            float2{middleX,  bottom}
        };
        const utf8* const arrEdgeMark[4] = { "spriteClip.frameEdge.left", "spriteClip.frameEdge.top", "spriteClip.frameEdge.right", "spriteClip.frameEdge.bottom" };
        for ( uint32 edge = 0; edge < 4; ++edge )
        {
            const float2& center = arrEdgeCenter[edge];
            EditorSelfTestMarks::recordRect( arrEdgeMark[edge], float2{ center._x - reach, center._y - reach }, float2{ center._x + reach, center._y + reach } );
        }
        const bool bInsideY = top - reach <= mouse._y && mouse._y <= bottom + reach;
        const bool bInsideX = left - reach <= mouse._x && mouse._x <= right + reach;
        if ( bInsideY && MathUtil::abs( mouse._x - left ) <= reach )
            return SpriteFrameEdge::Left;
        if ( bInsideY && MathUtil::abs( mouse._x - right ) <= reach )
            return SpriteFrameEdge::Right;
        if ( bInsideX && MathUtil::abs( mouse._y - top ) <= reach )
            return SpriteFrameEdge::Top;
        if ( bInsideX && MathUtil::abs( mouse._y - bottom ) <= reach )
            return SpriteFrameEdge::Bottom;
        return nullopt;
    }

    void SpriteClipPanel::handleAtlasPointer( const float2& imageMin, float32 side, bool bHovered )
    {
        const EditorPointerState&       pointer = EditorInputGUI::readPointer();
        const float2                    mouse   = pointer._position;
        const float2                    uv{ ( mouse._x - imageMin._x ) / side, ( mouse._y - imageMin._y ) / side };
        const optional<SpriteFrameEdge> nearEdge = findFrameEdgeNear( imageMin, side, mouse );
        if ( bHovered && pointer.wasPressed( EditorMouseButton::Left ) )
        {
            _bAtlasPress = SW_TRUE;
            _bEdgeMoved  = SW_FALSE;
            _dragStartUV = uv;
            _dragEdge    = nearEdge;
        }
        if ( _bAtlasPress == SW_FALSE )
            return;
        const bool bDragging = pointer.isDragging( EditorMouseButton::Left );
        if ( bDragging && _dragEdge.has_value() )
        {
            const bool bHorizontal = *_dragEdge == SpriteFrameEdge::Left || *_dragEdge == SpriteFrameEdge::Right;
            if ( _model.moveSelectedFrameEdge( *_dragEdge, bHorizontal ? uv._x : uv._y ) )
                _bEdgeMoved = SW_TRUE;
        }
        else if ( bDragging )
        {
            // 끄는 사각형은 선택이라 강조색 틀이다(뗄 때 프레임이 된다).
            const float32 fromX = imageMin._x + MathUtil::saturate( _dragStartUV._x ) * side;
            const float32 fromY = imageMin._y + MathUtil::saturate( _dragStartUV._y ) * side;
            const float32 toX   = imageMin._x + MathUtil::saturate( uv._x ) * side;
            const float32 toY   = imageMin._y + MathUtil::saturate( uv._y ) * side;
            ImGui::GetWindowDrawList()->AddRect( ImVec2( MathUtil::min( fromX, toX ), MathUtil::min( fromY, toY ) ), ImVec2( MathUtil::max( fromX, toX ), MathUtil::max( fromY, toY ) ),
                                                 EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Accent" ) ), 0.0f, 0, 1.5f );
        }
        if ( pointer.wasReleased( EditorMouseButton::Left ) == false )
            return;
        _bAtlasPress    = SW_FALSE;
        const bool bAdd = pointer.hasModifier( ModifierKey::Shift );
        if ( _dragEdge.has_value() && _bEdgeMoved == SW_TRUE )
        {
            _model.commitFrameEdit(); // 끄는 동안의 가장자리 이동은 되돌리기 하나다
        }
        else if ( pointer.wasClickedWithoutDrag( EditorMouseButton::Left ) )
        {
            (void)_model.pickAtlasCell( _dragStartUV._x, _dragStartUV._y, bAdd ); // 결과대로 모델이 알린다
        }
        else if ( _dragEdge.has_value() == false )
        {
            (void)_model.setFrameRegion( _dragStartUV, uv, bAdd ); // 결과대로 모델이 알린다
        }
        _dragEdge.reset();
    }

    void SpriteClipPanel::shutdown()
    {
        _atlasThumbnail.clear();
    }

    void SpriteClipPanel::drawAnimationSection()
    {
        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "AnimationsNameFirstFrameFrameCountLoopNone" ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "AddAnimation" ) } ) )
            (void)_model.addAnimation(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorSelfTestMarks::record( "spriteClip.addAnimation" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "RemoveAnimation" ) } ) )
            (void)_model.removeSelectedAnimation(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)

        const vector<SpriteClipAnimation>& listAnimation  = _model.getAnimations();
        const int32                        animationCount = static_cast<int32>( listAnimation.size() );
        for ( int32 animationIndex = 0; animationIndex < animationCount; ++animationIndex )
        {
            const EditorIDScope idScope( 2000 + animationIndex );
            if ( EditorWidgets::drawSelectable( { listAnimation[static_cast<size_t>( animationIndex )]._name.c_str(), _model.getSelectedAnimation() == animationIndex } ) )
                _model.selectAnimation( animationIndex );
        }

        SpriteClipAnimation* pAnimation = _model.editSelectedAnimation();
        if ( pAnimation == nullptr )
            return;
        fixed_string<constant::buffer::kMax64>& animationName = _model.editAnimationName();
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Name" ) );
        EditorWidgets::inputText( SW_WIDGET_ID( "##name" ), animationName.data(), animationName.capacity() );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            (void)_model.commitAnimationName(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "AnimationNameTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "FirstFrame" ) );
        EditorWidgets::inputInt( SW_WIDGET_ID( "##firstframe" ), &pAnimation->_firstFrame );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            (void)_model.commitAnimationRange(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "AnimationFirstFrameTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "FrameCount" ) );
        EditorWidgets::inputInt( SW_WIDGET_ID( "##framecount" ), &pAnimation->_frameCount );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            (void)_model.commitAnimationRange(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "AnimationFrameCountTip" ) );
        bool bLoop = pAnimation->_loopMode == LoopMode::Loop; // 체크 상자는 Once · Loop 둘만 고른다
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "LoopAlt" ), &bLoop } ) )
        {
            (void)_model.setSelectedAnimationLoopMode( bLoop ? LoopMode::Loop : LoopMode::Once );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSpriteClip", "AnimationLoopTip" ) );
    }

    bool SpriteClipPanel::saveDocument( AssetWriter& writer )
    {
        // 포커스한 이미지로 연 클립은 이미지 옆의 새 클립 파일로 저장하고 그 파일을 연다 - 이미지를 덮어쓰면 안 된다.
        // 이미지 옆에 이미 클립이 있으면 덮지 않는다. 이미지로 연 클립은 빈 새 클립이라 그 파일의 프레임 · 애니메이션을 지운다.
        const string clipPath = SpriteClipViewModel::computeClipPath( getLoadedAssetPath() );
        if ( validateSaveAsTarget( clipPath ) == false || _model.saveDocument( writer, clipPath ) == false )
            return false;
        if ( clipPath != getLoadedAssetPath() )
            requestOpenDocument( clipPath );
        return true;
    }

    void SpriteClipPanel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        appendFileToSave( SpriteClipViewModel::computeClipPath( getLoadedAssetPath() ), outListPath );
    }

    string SpriteClipPanel::captureDocumentText() const
    {
        return _model.captureText();
    }

    void SpriteClipPanel::applyDocumentText( string_view text )
    {
        _model.applyText( text );
    }
} // namespace sw::editor
