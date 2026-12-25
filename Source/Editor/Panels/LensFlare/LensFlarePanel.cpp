/**
 * @file LensFlarePanel.cpp
 * @brief 렌즈 플레어 창입니다. 렌즈 플레어(`*.lensflare.xml`)의 원소를 고치고, 빛 손잡이를 끌며 원소가 화면 위 어디에 놓이는지 봅니다.
 * @details 유니티 Lens Flare (SRP) 에셋의 원소 목록과 미리 보기 자리다. 문서 · 되돌리기 · 저장 · 검증과 칸 그리기는 틀(`CatalogDomainPanel`)이, 원소의 명령과 스프라이트 계산은
 *          `LensFlareEditModel`(Model/, ImGui 없음)이 든다. 자리 · 크기 · 가장자리 감쇠는 렌더러의 계산 그대로이고 모양의 결은 ImGui 도형으로 흉내 낸다 — 블룸 · 가림까지의 그림은 게임 화면이 정본이다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/EditorThumbnailCache.h"
#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorPlaneCanvas.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Catalog/CatalogDomainPanel.h"
#include "Editor/Panels/LensFlare/Model/LensFlareEditModel.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class LensFlarePanel
     * @brief 파일 머리말 참고.
     */
    class LensFlarePanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 120.0f, 36.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32         kListColumns = 30.0f;                                    ///< 원소 목록의 처음 폭(글자 칸 수)
        static constexpr float32         kViewLines   = 15.0f;                                    ///< 미리 보기 높이(글자 줄 수)
        static constexpr float32         kAspect      = 16.0f / 9.0f;                             ///< 미리 보기 화면의 가로 / 세로
        static constexpr float2          kInitialLight{ -1.0f, 0.5f };                            ///< 처음 빛 자리(평면 단위 — 격자점). 가운데면 원소가 모두 겹친다

        // 모양의 결 — lens_flare.hlsl 의 마스크를 ImGui 도형으로 옮긴 값(반지름 1 이 스프라이트 끝)
        static constexpr uint32  kGlowLayerCount  = 12;           ///< 빛무리를 이루는 겹친 원의 수
        static constexpr float32 kGlowOverlap     = 4.0f;         ///< 가운데에서 세기를 다 채우는 겹의 수
        static constexpr float32 kRingRadius      = 0.85f;        ///< 고리의 가운데 반지름
        static constexpr float32 kRingThickness   = 0.1f;         ///< 고리의 폭
        static constexpr float32 kStreakThickness = 1.0f / 16.0f; ///< 줄무늬의 세로 반 폭

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "lens_flare";

        LensFlarePanel();

        void        shutdown() override { _textureThumbnail.clear(); }
        const utf8* getPanelTitle() const override { return "Lens Flare"; }

        /** @brief 연 플레어의 원소 수입니다(감시 값 `Editor.LensFlareElementCount`). */
        uint32 getElementCount() const { return static_cast<uint32>( _model.getFlareElements().size() ); }
        /** @brief 고른 원소가 미리 보기에 놓인 가로 자리(평면 단위)입니다(감시 값 `Editor.LensFlareCenterX`). 고르지 않았거나 플레어가 꺼졌으면 false 입니다. */
        [[nodiscard]] bool tryGetSelectedCenterX( float32& outValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override { _selectedElement = 0; }
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdLensFlare", "NoFileHint" ); }

    private:
        /** @brief 빛 손잡이와 원소의 스프라이트입니다. 빛 자리는 보기라 문서에 적지 않는다. */
        void drawPreview();
        /** @brief 스프라이트 하나를 모양대로 그립니다. @p brightness 는 가장 밝은 원소가 1 이 되는 배율입니다. */
        void drawSprite( const EditorPlaneCanvas& canvas, uint32 index, float32 brightness );

    private:
        LensFlareEditModel             _model;
        EditorThumbnailCache           _textureThumbnail; ///< Image 원소의 텍스처
        vector<LensFlarePreviewSprite> _listSprite;       ///< 그리는 스프라이트(그릴 때마다 채운다 — 저장 공간을 다시 쓴다)
        EditorPlaneCanvasState         _viewState;        ///< 끄는 빛 손잡이
        float2                         _light;            ///< 빛 자리(평면 단위)
        float2                         _shownLight;       ///< 그린 빛 자리. 끄는 동안은 놓일 자리다
        uint32                         _selectedElement;
    };

    SW_EDITOR_PANEL( LensFlarePanel, LensFlarePanel::kPanelID, EditorPanelCategory::Tool, LensFlare );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLensFlareElementCount, "Editor.LensFlareElementCount", "Elements of the flare open in the Lens Flare window", LensFlarePanel, &LensFlarePanel::getElementCount,
                                   Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLensFlareCenterX, "Editor.LensFlareCenterX", "Horizontal place of the selected element in the Lens Flare preview", LensFlarePanel,
                                   &LensFlarePanel::tryGetSelectedCenterX, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLensFlareValidation, "Editor.LensFlareValidation", "CatalogValidationState name of the last game-loader check of the Lens Flare window", LensFlarePanel,
                                   &LensFlarePanel::getValidationState, Simulation );

    LensFlarePanel::LensFlarePanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "lensFlare", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack() } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _textureThumbnail{}
        , _listSprite{}
        , _viewState{}
        , _light{ kInitialLight }
        , _shownLight{ kInitialLight }
        , _selectedElement{ 0 }
    {
    }

    bool LensFlarePanel::tryGetSelectedCenterX( float32& outValue ) const
    {
        if ( _selectedElement >= _listSprite.size() )
            return false;
        outValue = _listSprite[_selectedElement]._center._x;
        return true;
    }

    void LensFlarePanel::drawCatalogList()
    {
        if ( const ScopedEditorChild listScope = EditorWidgets::beginChild( "##lensFlareElements", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            StringBuilder<constant::buffer::kMax64> label;
            for ( uint32 index = 0; index < getElementCount(); ++index )
            {
                const ScopedEditorID elementID( static_cast<int32>( index ) );
                label.clear();
                label.appendFormat( "%#   %#", _model.getShapeText( index ), Fmt( _model.getFlare()._listElement[index]._axisPosition, Format().precision( 2 ) ) );
                if ( EditorWidgets::drawSelectable( { label.c_str(), _selectedElement == index } ) )
                    _selectedElement = index;
                EditorAutomationTags::recordFormat( "lensFlare.item.%#", index ); // 시나리오가 원소를 고른다(editor/lens_flare_edit)
            }
        }
        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _selectedElement >= getElementCount() );
        const bool               bAdd          = EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdLensFlare", "AddElement" ) } );
        EditorAutomationTags::record( "lensFlare.addElement" );
        const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdLensFlare", "RemoveElement" ) } );
        EditorAutomationTags::record( "lensFlare.removeElement" );
        if ( bAdd )
        {
            const bool bAdded = _model.addFlareElement( _selectedElement );
            reportEdit( bAdded );
            if ( bAdded )
                ++_selectedElement;
        }
        else if ( bRemove )
        {
            const bool bRemoved = _model.removeFlareElement( _selectedElement );
            reportEdit( bRemoved );
            if ( bRemoved && _selectedElement > 0 )
                --_selectedElement;
        }
    }

    void LensFlarePanel::drawCatalogEditor()
    {
        _listSprite.clear();
        if ( drawLoadFailure() )
            return;
        drawPreview();
        ImGui::SeparatorText( SW_LOCKEY( "EdLensFlare", "Element" ) );
        const bool bElementSelected = _selectedElement < getElementCount();
        if ( bElementSelected )
            drawFieldRows( "element", _model.getFlareElements()[_selectedElement], *LensFlareElement::StaticType(), &_model.getFlare()._listElement[_selectedElement] );
        else
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLensFlare", "PickElementHint" ) );
        ImGui::SeparatorText( SW_LOCKEY( "EdLensFlare", "Flare" ) );
        drawFieldRows( "flare", _model.getDocument().getParsed().getRootIndex(), *LensFlareAsset::StaticType(), &_model.getFlare() );
    }

    void LensFlarePanel::drawPreview()
    {
        _textureThumbnail.update();
        _model.collectSprites( _shownLight, kAspect, _listSprite );
        float32 maxChannel = 0.0f;
        for ( const LensFlarePreviewSprite& sprite : _listSprite )
        {
            maxChannel = MathUtil::max( maxChannel, MathUtil::max( sprite._color._x, MathUtil::max( sprite._color._y, sprite._color._z ) ) );
        }
        const float2      viewMin{ -kAspect, -1.0f };
        const float2      viewMax{ kAspect, 1.0f };
        EditorPlaneCanvas canvas( "##lensFlareView", EditorHeight::lines( kViewLines ), viewMin, viewMax, _viewState );
        canvas.drawGrid( "lensFlare.view" );
        canvas.drawRectangle( viewMin, viewMax, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "Label" ) ) );
        const float32 brightness = maxChannel > 0.0f ? 1.0f / maxChannel : 0.0f;
        for ( uint32 index = 0; index < static_cast<uint32>( _listSprite.size() ); ++index )
        {
            drawSprite( canvas, index, brightness );
        }
        const EditorPlaneHandleResult handle = canvas.drawHandle( 0, _light, true );
        EditorAutomationTags::record( "lensFlare.light" ); // 시나리오가 빛을 끈다
        _shownLight = float2{ MathUtil::clamp( handle._position._x, viewMin._x, viewMax._x ), MathUtil::clamp( handle._position._y, viewMin._y, viewMax._y ) };
        if ( handle._bReleased )
            _light = _shownLight;
    }

    void LensFlarePanel::drawSprite( const EditorPlaneCanvas& canvas, uint32 index, float32 brightness )
    {
        const LensFlarePreviewSprite& sprite = _listSprite[index];
        const float2                  half   = sprite._halfSize;
        const float2                  spriteMin{ sprite._center._x - half._x, sprite._center._y - half._y };
        const float2                  spriteMax{ sprite._center._x + half._x, sprite._center._y + half._y };
        const float2                  low    = canvas.toScreen( spriteMin );
        const float2                  high   = canvas.toScreen( spriteMax );
        const float2                  middle = canvas.toScreen( sprite._center );
        const ImVec2                  center{ middle._x, middle._y };
        const float32                 radius = ( high._x - low._x ) * 0.5f; // 두 축의 축척이 같아 화면에서도 원이다
        if ( index == _selectedElement )
            canvas.drawRectangle( spriteMin, spriteMax, ImGui::GetColorU32( ImGuiCol_CheckMark ) );

        // ImGui 는 더하기 합성이 없다 — 색조는 가장 밝은 채널이 1 인 색으로, 세기는 불투명도로 보인다
        const float32 peak = MathUtil::max( sprite._color._x, MathUtil::max( sprite._color._y, sprite._color._z ) );
        if ( peak <= 0.0f )
            return;
        const float32 strength  = Color::encodeSRGB( MathUtil::saturate( peak * brightness ) );
        const Color   tint      = Color{ sprite._color._x / peak, sprite._color._y / peak, sprite._color._z / peak }.toSRGB();
        const uint32  color     = EditorColorUtil::toImU32( tint.withAlpha( strength ) );
        const uint32  clear     = EditorColorUtil::toImU32( tint.withAlpha( 0.0f ) );
        ImDrawList*   pDrawList = ImGui::GetWindowDrawList();
        switch ( sprite._shape )
        {
            case LensFlareShape::Glow:
            {
                // 겹친 원이 가운데로 갈수록 짙어진다(셰이더는 exp( -6 r² ))
                const uint32 layerColor = EditorColorUtil::toImU32( tint.withAlpha( strength / kGlowOverlap ) );
                for ( uint32 layer = 1; layer <= kGlowLayerCount; ++layer )
                {
                    pDrawList->AddCircleFilled( center, radius * static_cast<float32>( layer ) / static_cast<float32>( kGlowLayerCount ), layerColor );
                }
                break;
            }
            case LensFlareShape::Disc:
            {
                pDrawList->AddCircleFilled( center, radius, color );
                break;
            }
            case LensFlareShape::Ring:
            {
                pDrawList->AddCircle( center, radius * kRingRadius, color, 0, MathUtil::max( radius * kRingThickness, 1.0f ) );
                break;
            }
            case LensFlareShape::Streak:
            {
                // 양 끝으로 꺼지는 가로 줄
                const float32 thickness = MathUtil::max( radius * kStreakThickness, 1.0f );
                pDrawList->AddRectFilledMultiColor( ImVec2( center.x - radius, center.y - thickness ), ImVec2( center.x, center.y + thickness ), clear, color, color, clear );
                pDrawList->AddRectFilledMultiColor( ImVec2( center.x, center.y - thickness ), ImVec2( center.x + radius, center.y + thickness ), color, clear, clear, color );
                break;
            }
            case LensFlareShape::Image:
            {
                // 화면 y 는 아래로 늘어 low 의 y 가 아래쪽이다
                void* const pTexture = _textureThumbnail.findTexture( _model.getFlare()._listElement[index]._texture.get() );
                if ( pTexture != nullptr )
                    pDrawList->AddImage( reinterpret_cast<ImTextureID>( pTexture ), ImVec2( low._x, high._y ), ImVec2( high._x, low._y ), ImVec2( 0.0f, 0.0f ), ImVec2( 1.0f, 1.0f ), color );
                else
                    pDrawList->AddRect( ImVec2( low._x, high._y ), ImVec2( high._x, low._y ), color );
                break;
            }
        }
    }
} // namespace sw::editor
