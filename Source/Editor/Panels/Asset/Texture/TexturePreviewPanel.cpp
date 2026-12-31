/**
 * @file TexturePreviewPanel.cpp
 * @brief 임포트한 텍스처(`*.dds`)의 형식 · 크기 · 밉을 보이고 채널과 밉을 골라 보는 창입니다(언리얼 Texture 에디터, 유니티 텍스처 인스펙터 미리보기에 해당합니다).
 * @details 읽기 · 밉 풀기 · 이미지 만들기는 `TexturePreviewViewModel`(Model/, ImGui 없음)이 하고, 이 창은 그리기만 한다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/Texture/Model/TexturePreviewViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class TexturePreviewPanel
     * @brief 연 텍스처의 밉 하나를 고른 채널로 보입니다. 원본 이미지를 열면 그 원본을 임포트한 DDS 를 보인다.
     * @details 보기 전용이다. DDS 는 임포트의 산출물이라 이 창이 저장하지 않고, 임포트 설정은 Inspector 가 고친다. 다시 임포트하면 창이 스스로 새 파일을 읽는다.
     */
    class TexturePreviewPanel : public EditorDocumentPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "texture_preview";

        TexturePreviewPanel();

        const utf8* getPanelTitle() const override { return "Texture Preview"; }
        void        shutdown() override;

        /** @brief 마지막으로 그린 값입니다(감시 값 `Editor.TexturePreview…`). */
        const TexturePreviewViewModel::State& getViewState() const { return _viewState; }

    protected:
        void               drawDocumentContent() override;
        void               onPanelClosed() override;
        [[nodiscard]] bool saveDocument( AssetWriter& /*writer*/ ) override { return false; }
        bool               canSaveDocument() const override { return false; }
        bool               canAcceptDocumentPath( string_view assetPath ) const override { return TexturePreviewViewModel::isTextureDocument( assetPath ); }

    private:
        ReadResult loadDocument( string_view path ) override { return loadModelDocument( _model, path ); }
        /** @brief DDS 는 워커가 읽는다(`TexturePreviewViewModel::prepareRead`). */
        bool prepareDocumentRead( string_view path, EditorDocumentPreparedRead& outPrepared ) override { return _model.prepareRead( path, outPrepared ); }
        /** @brief 형식 · 크기 · 밉 수 · 바이트 줄입니다. */
        void drawInfo() const;
        /** @brief 채널 라디오와 밉 슬라이더입니다. 보기만 바꾸므로 되돌리기에 남기지 않는다. */
        void drawViewControls();
        void drawImage() const;

    private:
        static constexpr float32          kMipColumns  = 16.0f;                                    ///< 밉 슬라이더 폭(글자 칸 수)
        static constexpr EditorTextExtent kInitialSize = EditorTextExtent::ofText( 80.0f, 36.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)

        TexturePreviewViewModel        _model;
        TexturePreviewViewModel::State _viewState;
    };

    SW_EDITOR_PANEL( TexturePreviewPanel, TexturePreviewPanel::kPanelID, EditorPanelCategory::Tool, TexturePreview );
    SW_AUTOMATION_WATCH( editorTexturePreviewChannel, "Editor.TexturePreviewChannel", "RenderTargetChannel name of the channel the Texture Preview panel shows",
                         (&EditorPanelWatch::readField<&TexturePreviewPanel::getViewState, &TexturePreviewViewModel::State::_channel>), Simulation );
    SW_AUTOMATION_WATCH( editorTexturePreviewMip, "Editor.TexturePreviewMip", "Mip level shown in the Texture Preview panel",
                         (&EditorPanelWatch::readField<&TexturePreviewPanel::getViewState, &TexturePreviewViewModel::State::_mip>), Simulation );
    SW_AUTOMATION_WATCH( editorTexturePreviewMipCount, "Editor.TexturePreviewMipCount", "Mip levels of the texture open in the Texture Preview panel, 0 when none is read",
                         (&EditorPanelWatch::readField<&TexturePreviewPanel::getViewState, &TexturePreviewViewModel::State::_mipCount>), Simulation );
    SW_AUTOMATION_WATCH( editorTexturePreviewFormat, "Editor.TexturePreviewFormat", "DXGI format number of the texture open in the Texture Preview panel, 0 when none is read",
                         (&EditorPanelWatch::readField<&TexturePreviewPanel::getViewState, &TexturePreviewViewModel::State::_format>), Simulation );
    SW_AUTOMATION_WATCH( editorTexturePreviewImageWidth, "Editor.TexturePreviewImageWidth", "Width of the decoded mip image in the Texture Preview panel, 0 while it is being decoded",
                         (&EditorPanelWatch::readField<&TexturePreviewPanel::getViewState, &TexturePreviewViewModel::State::_imageWidth>), Simulation );

    TexturePreviewPanel::TexturePreviewPanel()
        : EditorDocumentPanel{ EditorAssetType{ Texture2D::kAssetType }, EditorDocumentLoadPolicy::OnFocus, kInitialSize }
        , _model{}
        , _viewState{}
    {
    }

    void TexturePreviewPanel::shutdown()
    {
        _model.releaseTexture();
        EditorDocumentPanel::shutdown();
    }

    void TexturePreviewPanel::onPanelClosed()
    {
        _model.releaseTexture(); // 파일 전체와 푼 밉을 들고 있다 — 다시 열면 첫 그리기가 읽는다
        _viewState = TexturePreviewViewModel::State{};
        EditorDocumentPanel::onPanelClosed();
    }

    void TexturePreviewPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        if ( isDocumentLoaded() == false )
        {
            // 새 문서를 읽는 동안은 앞 문서의 상태를 모으지 않는다 — 앞 문서의 다시 읽기가 같은 읽기 잡을 갈아치운다(`TexturePreviewViewModel::prepareRead`)
            _viewState = TexturePreviewViewModel::State{};
            drawDocumentOpenBar( "texture" );
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "ReadingDocument" ) );
            return;
        }
        gatherViewState( _model, _viewState );
        drawDocumentOpenBar( "texture" );

        if ( getLoadedAssetPath().empty() )
        {
            drawEmptyState( SW_LOCKEY( "EdLabel", "OpenATextureToLookAtIt" ) );
            return;
        }
        ImGui::TextDisabled( "%s", _viewState._importedPath.c_str() );
        drawDocumentFileButton( EditorDocumentFileAction::Reload, "texture", SW_LOCKEY( "EdTip", "ReadTheImportedTextureAgain" ) );
        if ( _viewState._mipCount > 0 )
        {
            drawInfo();
            drawViewControls();
            drawImage();
        }
        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    void TexturePreviewPanel::drawInfo() const
    {
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "TextureInfo",
                                                 TextArgumentList().addText( "format", _viewState._formatName ).addInteger( "width", static_cast<int64>( _viewState._width ) ).addInteger( "height", static_cast<int64>( _viewState._height ) ).addInteger( "mipCount", static_cast<int64>( _viewState._mipCount ) ).addText( "bytes", StringUtil::formatByteSize( _viewState._dataBytes ) ) )
                                    .c_str() );
        if ( _viewState._layerCount > 1 || _viewState._depth > 1 )
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "TextureLayers", TextArgumentList().addInteger( "layerCount", static_cast<int64>( _viewState._layerCount ) ).addInteger( "depth", static_cast<int64>( _viewState._depth ) ) ).c_str() );
    }

    void TexturePreviewPanel::drawViewControls()
    {
        for ( uint32 channelIndex = 0; channelIndex < kEnumCount<RenderTargetChannel>; ++channelIndex )
        {
            const RenderTargetChannel channel = static_cast<RenderTargetChannel>( channelIndex );
            const utf8*               pLabel  = RenderTargetViewParams::getChannelLabel( channel );
            if ( channelIndex > 0 )
                EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( pLabel ) );
            if ( EditorWidgets::drawToggle( { EditorToggleType::Radio, pLabel, nullptr, _viewState._channel == channel } ) )
                _model.setChannel( channel );
            EditorAutomationTags::recordFormat( "texture.channel.%#", pLabel );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "ShowOneTextureChannelAsGray" ) );
        }
        if ( _viewState._mipCount <= 1 )
            return;
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EditorRenderTarget", "MipLabel" ) );
        EditorChrome::setNextItemWidthColumns( kMipColumns );
        int32 mip = static_cast<int32>( _viewState._mip );
        if ( EditorWidgets::sliderInt( SW_WIDGET_ID( "##Mip" ), &mip, 0, static_cast<int32>( _viewState._mipCount ) - 1 ) )
            _model.setMip( static_cast<uint32>( MathUtil::max( mip, 0 ) ) ); // Ctrl+클릭으로 친 값은 범위를 넘을 수 있다
        EditorAutomationTags::record( "texture.mip" );
        ImGui::SameLine();
        ImGui::TextDisabled( "%ux%u", _viewState._mipWidth, _viewState._mipHeight );
    }

    void TexturePreviewPanel::drawImage() const
    {
        if ( _viewState._bUndecodable != SW_FALSE )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderTarget", "FormatNotReadable" ) );
            return;
        }
        if ( _viewState._pTextureID == nullptr )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdLabel", "DecodingTexture" ) );
            return;
        }
        // 창에 맞춘다. 상태 줄이 아래에 남게 한 줄을 뺀다.
        const ImVec2  available  = ImGui::GetContentRegionAvail();
        const float32 areaHeight = MathUtil::max( available.y - ImGui::GetTextLineHeightWithSpacing(), 1.0f );
        const float32 width      = static_cast<float32>( _viewState._width );
        const float32 height     = static_cast<float32>( _viewState._height );
        const float32 scale      = MathUtil::min( MathUtil::max( available.x, 1.0f ) / width, areaHeight / height );
        EditorWidgets::image( _viewState._pTextureID, EditorSize::measured( width * scale, height * scale ) );
        EditorAutomationTags::record( "texture.preview" );
    }
} // namespace sw::editor
