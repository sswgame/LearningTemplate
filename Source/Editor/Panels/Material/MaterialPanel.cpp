#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/Asset/Texture/TextureImporter.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorDisplayNameUtil.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Panels/Material/Model/MaterialPreviewInputs.h"
#include "Editor/Panels/Material/Model/MaterialViewModel.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Core/ShaderSourceAsset.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @brief 마스터 머티리얼 XML을 편집합니다.
     * @details 미리보기는 둘이다 — 렌더러가 그리는 미리보기 씬의 구(`EditorPreviewPanel`, 메인 씬과 섞이지 않는다)와,
     *          값으로 CPU 에서 셰이딩한 작은 구(`MaterialPreviewInputs` — 렌더 타깃이 없을 때의 폴백이자 감시 값 `Editor.MaterialPreviewRedMinusBlue` 의 출처).
     *          편집 사본 · 입력란 · 읽기 · 쓰기 · 미리보기 구 걸기는 `MaterialViewModel`(Model/, ImGui 없음)이 들고, 이 창은 위젯 · CPU 구 그리기와 문서 dirty · 되돌리기 기록만 맡는다.
     */
    class MaterialPanel : public EditorPreviewPanel
    {
    private:
        /** @brief 값이 기본값과 다르면 true 입니다. 기본값이 없는 칸(텍스처 슬롯)은 되돌릴 곳이 없어 늘 false 다. */
        static bool isModified( const MaterialProperty& prop ) { return prop._defaultValue.empty() == false && prop._value != prop._defaultValue; }

        /// @brief 미리보기 한 변(96 DPI 기준 픽셀)입니다. CPU 구와 미리보기 씬 뷰포트의 높이가 같다.
        static constexpr EditorPx kPreviewSide{ 160.0f };
        /// @brief 미리보기 씬 뷰포트의 가로 / 세로 비율입니다.
        static constexpr float32 kPreviewSceneAspect = 1.5f;
        /**
         * @brief 값 글을 형식대로 읽지 못한 행입니다. 0 으로 메운 슬라이더 대신 경고 표시와 원문 칸을 보여 사용자가 글을 고치게 한다.
         * @return 원문 칸을 고쳤으면 true 입니다(다른 행과 같이 편집으로 알린다).
         */
        static bool drawUnreadableValue( const utf8* pLabel, MaterialProperty& prop )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "!" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "ThisValueDoesNotMatchItsType" ) );
            ImGui::SameLine();
            return EditorWidgets::drawTextField( pLabel, prop._value );
        }

        /** @brief 실수 @p count 개짜리 프로퍼티를 그립니다. 읽지 못한 값은 원문 칸으로 보인다. 바뀌었으면 true 입니다. */
        static bool drawFloatProperty( const utf8* pLabel, EditorWidgetID widgetID, MaterialProperty& prop, uint32 count )
        {
            float32 arrValue[4]{};
            if ( MaterialPreviewInputs::parseValue( prop._value, count, prop._type == MaterialPropertyKind::Color, arrValue ) == false )
                return drawUnreadableValue( pLabel, prop );
            const bool bRange   = prop._type == MaterialPropertyKind::Range && prop._min < prop._max;
            const bool bChanged = EditorWidgets::drawFloatsRow( pLabel, widgetID, arrValue, count, count == 4, bRange ? prop._min : 0.0f, bRange ? prop._max : 0.0f );
            if ( bChanged )
                MaterialViewModel::writeFloats( prop._value, arrValue, count );
            return bChanged;
        }

        /**
         * @brief 머티리얼 프로퍼티 하나를 타입에 맞는 위젯으로 그립니다. 바뀌었으면 true 입니다.
         * @details 경우마다 짧은 `switch` 디스패처라 나누지 않습니다(`LongFunctions` 의 유지 기준). 타입을 더하면 `switch` 에 경우가 없다는 경고가 서므로 빠뜨릴 수 없습니다.
         */
        static bool drawTypedProperty( MaterialProperty& prop )
        {
            const string                             label = EditorDisplayNameUtil::chooseLabel( prop._displayName, prop._name ); // 인스펙터와 같은 이름표 규칙
            StringBuilder<constant::buffer::kMax256> id;
            id.appendFormat( "##%#", label );
            const utf8*          pLabel   = label.c_str();
            const EditorWidgetID widgetID = EditorWidgetID::fromString( id.c_str() );
            const utf8*          pID      = id.c_str(); // 이름표는 왼쪽 열(`drawPropertyRowLabel`)에 둔다 — 셰이더 · 텍스처 슬롯과 같은 쪽이다
            if ( prop._value.empty() )
                prop._value = prop._defaultValue;

            switch ( prop._type )
            {
                case MaterialPropertyKind::Bool:
                {
                    bool bValue{ false };
                    if ( StringUtil::tryParseBool( prop._value, bValue ) == false )
                        return drawUnreadableValue( pLabel, prop );
                    EditorWidgets::drawPropertyRowLabel( pLabel );
                    if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, pID, &bValue } ) )
                    {
                        prop._value = bValue ? "true" : "false";
                        return true;
                    }
                    return false;
                }
                case MaterialPropertyKind::Float:
                case MaterialPropertyKind::Range:
                {
                    return drawFloatProperty( pLabel, widgetID, prop, 1 );
                }
                case MaterialPropertyKind::Float2:
                {
                    return drawFloatProperty( pLabel, widgetID, prop, 2 );
                }
                case MaterialPropertyKind::Float3:
                {
                    return drawFloatProperty( pLabel, widgetID, prop, 3 );
                }
                case MaterialPropertyKind::Color:
                case MaterialPropertyKind::Float4:
                {
                    return drawFloatProperty( pLabel, widgetID, prop, 4 ); // 넷짜리는 색 칸으로 고친다
                }
                case MaterialPropertyKind::Int:
                {
                    int32 iValue{ 0 };
                    if ( StringUtil::parseInt( prop._value, iValue ) == false )
                        return drawUnreadableValue( pLabel, prop ); // 0 으로 보이면 건드릴 때 원문을 덮는다
                    EditorWidgets::drawPropertyRowLabel( pLabel );
                    const bool bChanged = EditorWidgets::dragInt( widgetID, &iValue );
                    if ( bChanged )
                        prop._value = to_string( iValue );
                    return bChanged;
                }
                case MaterialPropertyKind::Enum:
                {
                    int32 selected{ 0 };
                    if ( StringUtil::parseInt( prop._value, selected ) == false )
                        return drawUnreadableValue( pLabel, prop );
                    const utf8* pPreview = prop._value.c_str();
                    for ( const MaterialEnumEntry& entry : prop._listEnumEntry )
                    {
                        if ( static_cast<int32>( entry._value ) == selected )
                            pPreview = entry._name.c_str();
                    }
                    bool bChanged{ false };
                    if ( const ScopedEditorMenu combo = EditorWidgets::beginCombo( pLabel, pPreview ) )
                    {
                        for ( const MaterialEnumEntry& entry : prop._listEnumEntry )
                        {
                            const bool bSelected = ( static_cast<int32>( entry._value ) == selected );
                            if ( EditorWidgets::drawSelectable( { entry._name.c_str(), bSelected } ) )
                            {
                                prop._value = to_string( entry._value );
                                bChanged    = true;
                            }
                        }
                    }
                    return bChanged;
                }
                case MaterialPropertyKind::Texture2D:
                case MaterialPropertyKind::TextureCube:
                case MaterialPropertyKind::Texture3D:
                case MaterialPropertyKind::Texture2DArray:
                {
                    // 텍스처는 값 글이 아니라 에셋 칸 하나다 — 파일의 칸(`MaterialPropertyParams::_assetPath`)이 쿠킹본만 받아 원본 이미지를 놓으면 그 쿠킹본을 적는다.
                    string path = prop._assetPath;
                    if ( EditorWidgets::drawAssetSlot( pLabel, path, MaterialViewModel::kTextureSlotExtensionList ) == false )
                        return false;
                    AssetRef<Texture2D> texture;
                    if ( texture.assign( TextureImporter::resolveTextureAsset( path ) ) == false )
                        return false; // 종류가 다른 에셋을 놓았다 — 칸이 이유를 남겼다
                    prop._assetPath = texture.path();
                    return true;
                }
                case MaterialPropertyKind::Float4x4:
                case MaterialPropertyKind::Uint:
                case MaterialPropertyKind::Uint2:
                case MaterialPropertyKind::Uint3:
                case MaterialPropertyKind::Uint4:
                case MaterialPropertyKind::Int2:
                case MaterialPropertyKind::Int3:
                case MaterialPropertyKind::Int4:
                case MaterialPropertyKind::BitFlag:
                case MaterialPropertyKind::ChannelMask:
                case MaterialPropertyKind::Keyword:
                case MaterialPropertyKind::Unknown:
                case MaterialPropertyKind::Count:
                {
                    return EditorWidgets::drawTextField( pLabel, prop._value );
                }
            }
        }

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "material";

        MaterialPanel();

        /** @brief 지난 그리기의 미리보기 평균 (R - B)(0..255)입니다. 지난 프레임에 그리지 않았으면 false 입니다(감시 값 `Editor.MaterialPreviewRedMinusBlue`). */
        [[nodiscard]] bool tryGetPreviewRedMinusBlue( float32& outValue ) const { return _model.tryGetPreviewRedMinusBlue( outValue ); }
        /** @brief 미저장 편집 때문에 "그래도 바꿀까요?" 대답을 기다리는 중이면 true 입니다(감시 값 `Editor.MaterialSwitchPending`). */
        bool isWaitingForSwitchAnswer() const { return isSwitchConfirmPending(); }

        /** @brief 기본값과 다른 프로퍼티 수입니다(감시 값 `Editor.MaterialModifiedPropertyCount`). */
        uint32 countModifiedProperties() const;

    protected:
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        string             captureDocumentText() const override;
        [[nodiscard]] bool applyDocumentText( string_view text ) override;

        /** @brief 창이 접히거나 탭이 가려져 내용을 그리지 않은 프레임입니다 — 지난 미리보기 값은 더 이상 지금 문서의 것이 아니다. */
        void onPanelCollapsed() override { _model.beginFrame(); }

        /** @brief 미리보기 씬에 구 하나(`PreviewSubject`)를 스폰하고 카메라를 맞춥니다. */
        void        populatePreviewScene( Scene& scene ) override;
        string_view getPreviewModel() const override { return _model.getPreviewModel(); }
        void        setPreviewModel( string_view meshID ) override { _model.setPreviewModel( getPreviewScene(), meshID ); }

    private:
        /** @brief 문서를 읽어 내용을 채웁니다. 읽음 표시는 기반이 결과로 합니다(`EditorDocumentPanel::reloadDocument`). */
        ToolAssetLoadResult loadDocument( string_view path ) override;
        /** @brief 편집 사본을 선택 오브젝트와 캐시 사본에 바로 보입니다. */
        void applyLivePreview();
        /** @brief 머티리얼 값으로 셰이딩한 구 미리보기를 그립니다(`MaterialPreviewInputs`). */
        void drawPreview();
        /** @brief 미리보기 구가 지금 문서의 머티리얼을 쓰게 합니다(경로가 바뀌었을 때만). */
        void syncPreviewSubjectMaterial();
        /** @brief 프로퍼티 목록(검색 · 행마다 기본값 되돌리기)을 그립니다. 언리얼 머티리얼 인스턴스 에디터의 파라미터 목록과 같은 자리다. */
        void drawPropertyList();

    private:
        /** @brief CPU 구 미리보기의 꼭짓점 하나입니다(단위 원 안의 자리와 셰이딩한 색). */
        struct PreviewVertex
        {
            float32 _nx;
            float32 _ny;
            ImU32   _color;
        };

    private:
        MaterialViewModel                      _model;
        fixed_string<constant::buffer::kMax64> _propertyFilter;      ///< 프로퍼티 검색 글(이름 · 표시 이름 부분 일치)
        MaterialPreviewInputs                  _previewInputs;       ///< `_listPreviewVertex` 를 셈한 때의 입력
        vector<PreviewVertex>                  _listPreviewVertex;   ///< 구 미리보기 꼭짓점(비어 있으면 아직 셈하지 않았다)
        float32                                _previewRedMinusBlue; ///< 같은 입력의 평균 (R - B)
        MaterialProperty                       _editedProperty;      ///< 프로퍼티 목록이 행마다 위젯으로 고치는 사본(`drawPropertyList` 안에서만 쓴다)
    };

    SW_EDITOR_PANEL( MaterialPanel, MaterialPanel::kPanelID, EditorPanelCategory::Tool, Material );
    SW_AUTOMATION_PANEL_WATCH( editorMaterialPreviewRedMinusBlue, "Editor.MaterialPreviewRedMinusBlue",
                               "Mean (R - B) of the Material panel's sphere preview in the last frame (0..255; red materials are high)",
                               MaterialPanel, &MaterialPanel::tryGetPreviewRedMinusBlue, Render );
    SW_AUTOMATION_PANEL_WATCH( editorMaterialDocumentIsWatchAsset, "Editor.MaterialDocumentIsWatchAsset",
                               "1 when the document open in the Material panel is gv_editorWatchAsset (tells a document switch that did not happen from a preview that did not follow)",
                               MaterialPanel, &EditorPreviewPanel::tryGetDocumentIsWatchAsset, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorMaterialSwitchPending, "Editor.MaterialSwitchPending",
                               "1 while the Material panel waits for the 'unsaved changes, switch anyway?' answer - the new document is not opened until then",
                               MaterialPanel, &MaterialPanel::isWaitingForSwitchAnswer, Render );
    SW_AUTOMATION_PANEL_WATCH( editorMaterialPreviewSceneFrames, "Editor.MaterialPreviewSceneFrames",
                               "Frames the Material panel asked the renderer to draw its preview scene (0 until the panel shows a document)",
                               MaterialPanel, &EditorPreviewPanel::getPreviewSceneFrameCount, Render );

    SW_AUTOMATION_PANEL_WATCH( editorMaterialModifiedPropertyCount, "Editor.MaterialModifiedPropertyCount",
                               "Properties of the Material panel's document whose value differs from the default (each shows a reset button)",
                               MaterialPanel, &MaterialPanel::countModifiedProperties, Simulation );

    MaterialPanel::MaterialPanel()
        : EditorPreviewPanel{ EditorAssetType{ Material::kAssetType }, EditorDocumentLoadPolicy::OnFocus }
        , _model{}
        , _propertyFilter{}
        , _previewInputs{}
        , _listPreviewVertex{}
        , _previewRedMinusBlue{ 0.0f }
        , _editedProperty{}
    {
        _model.setDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델이 낸다(감사 E-16)
    }

    void MaterialPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        beginPreviewFrame();
        drawDocumentOpenBar( "material" );
        _model.beginFrame();

        if ( getLoadedAssetPath().empty() )
        {
            drawEmptyState( SW_LOCKEY( "EditorMaterial", "OpenMaterialHint" ) );
            return;
        }

        // 문서 경로는 위의 문서 고르기 칸이 보인다 — 같은 경로를 한 줄 더 쓰지 않는다.
        // 글 단추 셋(다시 읽기 · 저장 · 선택에 적용)은 아이콘 단추 + 툴팁으로 줄인다(언리얼 머티리얼 에디터 툴바 · Godot 인스펙터 머리 줄과 같은 모양).
        (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "material", SW_LOCKEY( "EditorMaterial", "ReloadTip" ), EditorButtonKind::Icon );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "material", SW_LOCKEY( "EditorMaterial", "SaveTip" ), EditorButtonKind::Icon );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonKind::Icon, "##materialApply", false, SW_EDITOR_ICON( "Check" ), SW_LOCKEY( "EditorMaterial", "ApplyToSelectionTip" ) } ) )
            applyLivePreview();
        drawPreview();
        // 렌더러가 그리는 미리보기 씬의 구 — 메인 뷰포트의 선택 오브젝트를 빌리지 않는다.
        syncPreviewSubjectMaterial();
        ImGui::SameLine();
        const float32 previewSide = kPreviewSide.toScreen();
        drawPreviewViewport( float2{ previewSide * kPreviewSceneAspect, previewSide }, false ); // 기즈모가 없다
        EditorAutomationTags::record( "material.previewScene" );

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "NameAlt" ) );
        EditorWidgets::inputText( SW_WIDGET_ID( "##name" ), _model.editNameBuffer() );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
        {
            _model.commitName();
            applyLivePreview();
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMaterial", "NameTip" ) );
        string shaderPath = _model.getShaderPath();
        {
            const ScopedEditorChrome groupScope = EditorChrome::beginGroup(); // 슬롯은 항목 여럿이라 툴팁을 그룹 전체에 붙인다
            if ( EditorWidgets::drawAssetSlot( SW_LOCKEY( "EdWidget", "Shader" ), shaderPath, ShaderSourceAsset::kFileSuffix ) )
                _model.setShaderPath( shaderPath );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMaterial", "ShaderTip" ) );

        ImGui::Separator();
        drawPropertyList();

        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    void MaterialPanel::drawPropertyList()
    {
        // 머티리얼은 프로퍼티가 수십 개라 이름으로 찾는 칸을 둔다(언리얼 머티리얼 인스턴스 에디터 · 유니티 머티리얼 인스펙터의 검색과 같은 자리).
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Properties" ) );
        ImGui::SameLine();
        EditorWidgets::drawSearchField( "##materialPropFilter", _propertyFilter, SW_LOCKEY( "EditorInspector", "SearchPropertiesHint" ), EditorWidth::fill(), false, "material.propertyFilter" );

        const EditorListFilter          filter{ _propertyFilter.c_str() };
        const Material&                 material = _model.getMaterial();
        const vector<MaterialProperty>& listProp = material.getProperties();
        uint32                          shownCount{ 0 };
        for ( uint32 propIndex = 0; propIndex < static_cast<uint32>( listProp.size() ); ++propIndex )
        {
            const MaterialProperty& source = listProp[propIndex];
            if ( source._bHidden == SW_TRUE || filter.matchesAny( { source._name, source._displayName } ) == false )
                continue;
            // 위젯은 프로퍼티 사본을 고친다 — 사본에 쓰는 것은 모델 연산이다(되돌리기 이름 · 알림도 모델이 정한다, 감사 E-16)
            MaterialProperty& edited      = _editedProperty; // 멤버에 대입해 글 · 목록 저장 공간을 행마다 다시 쓴다(지역 사본은 행 × 프레임마다 할당한다)
            edited                        = source;
            MaterialProperty* const pProp = &edited;
            ++shownCount;
            const ScopedEditorID idScope( static_cast<int32>( propIndex ) );
            // 값 칸 휠클릭 = 기본값으로(R10) — 되돌리기 단추와 같은 조건 · 같은 모델 연산이다.
            const bool         bModified     = isModified( *pProp );
            ScopedEditorChrome resetGroup    = EditorWidgets::beginResetToDefaultGroup();
            bool               bChanged      = drawTypedProperty( edited );
            bool               bHovered      = false;
            const bool         bResetByWheel = resetGroup.finishResetToDefaultGroup( bModified, bHovered );
            EditorAutomationTags::recordFormat( "material.property.%s", pProp->_name.c_str() );
            // 기본값과 다른 행만 되돌리기 단추를 둔다 — 인스펙터와 같은 공용 단추라 모양 · 툴팁이 같다.
            if ( bModified )
            {
                const bool bResetPressed   = EditorWidgets::drawButton( { EditorButtonKind::Small, "##reset", false, SW_EDITOR_ICON( "Refresh" ), SW_LOCKEY( "EditorInspector", "ResetToDefaultTooltip" ) } );
                const bool bResetRequested = bResetPressed || bResetByWheel;
                if ( bResetRequested && _model.resetProperty( hashed_string( pProp->_name.c_str() ) ) )
                {
                    applyLivePreview();
                    bChanged = false; // 되돌린 값이 사본의 값이다 — 위젯이 고친 사본을 다시 쓰지 않는다
                }
                EditorAutomationTags::recordFormat( "material.reset.%s", pProp->_name.c_str() );
            }
            if ( bChanged && _model.setProperty( edited ) )
                applyLivePreview();
        }
        if ( shownCount == 0 && filter.isActive() )
            EditorWidgets::drawNoSearchResultHint( filter.getText() );
    }

    uint32 MaterialPanel::countModifiedProperties() const
    {
        uint32 count{ 0 };
        for ( const MaterialProperty& prop : _model.getMaterial().getProperties() )
        {
            if ( prop._bHidden != SW_TRUE && isModified( prop ) )
                ++count;
        }
        return count;
    }

    void MaterialPanel::drawPreview()
    {
        // 구를 고리 · 조각으로 나눈 삼각형 부채에 꼭짓점마다 셈한 색을 칠한다(ImGui 가 꼭짓점 색을 보간한다).
        constexpr int32 kRingCount    = 20;
        constexpr int32 kSegmentCount = 48;

        // 꼭짓점 색 961 개와 평균 (R - B) 는 입력(기본색 · 방출 · 거칠기 · 금속성)이 바뀐 프레임에만 셈한다 — 셰이딩은 꼭짓점마다 sqrt · pow 가 든다.
        const MaterialPreviewInputs inputs = MaterialPreviewInputs::makeFromProperties( _model.getMaterial().getProperties() );
        if ( _listPreviewVertex.empty() || inputs != _previewInputs )
        {
            _previewInputs = inputs;
            _listPreviewVertex.clear();
            _listPreviewVertex.reserve( static_cast<size_t>( 1 + kRingCount * kSegmentCount ) );
            const auto addVertex = [&]( float32 nx, float32 ny )
            {
                const float3 color = MaterialPreviewInputs::shadePoint( inputs, nx, ny );
                _listPreviewVertex.push_back( PreviewVertex{ nx, ny, EditorColorUtil::toImU32( Color{ color._x, color._y, color._z, 1.0f } ) } );
            };
            addVertex( 0.0f, 0.0f );
            for ( int32 ring = 1; ring <= kRingCount; ++ring )
            {
                // 가장자리일수록 촘촘하게 — 빛이 꺾이는 테두리가 매끈하다.
                const float32 ringRatio = MathUtil::sin( static_cast<float32>( ring ) / static_cast<float32>( kRingCount ) * MathUtil::kHalfPi ) * 0.999f;
                for ( int32 segment = 0; segment < kSegmentCount; ++segment )
                {
                    const float32 angle = static_cast<float32>( segment ) / static_cast<float32>( kSegmentCount ) * MathUtil::kTwoPi;
                    addVertex( MathUtil::cos( angle ) * ringRatio, MathUtil::sin( angle ) * ringRatio );
                }
            }
            _previewRedMinusBlue = MaterialPreviewInputs::computeMeanRedMinusBlue( inputs );
        }
        const float32 side        = kPreviewSide.toScreen();
        const ImVec2  minPosition = ImGui::GetCursorScreenPos();
        EditorWidgets::dummy( EditorSize::measured( side, side ) );
        EditorAutomationTags::record( "material.preview" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMaterial", "PreviewTip" ) );

        ImDrawList*   pDrawList = ImGui::GetWindowDrawList();
        const float32 radius    = side * 0.5f - 2.0f;
        const ImVec2  center( minPosition.x + side * 0.5f, minPosition.y + side * 0.5f );
        pDrawList->AddRectFilled( minPosition, ImVec2( minPosition.x + side, minPosition.y + side ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "FrameBg" ) ), 4.0f );

        const ImVec2 whiteUV    = ImGui::GetFontTexUvWhitePixel();
        const int32  vtxCount   = 1 + kRingCount * kSegmentCount;
        const int32  indexCount = 3 * kSegmentCount + 6 * kSegmentCount * ( kRingCount - 1 );
        pDrawList->PrimReserve( indexCount, vtxCount );
        const ImDrawIdx baseIndex = static_cast<ImDrawIdx>( pDrawList->_VtxCurrentIdx );
        for ( const PreviewVertex& vertex : _listPreviewVertex )
        {
            pDrawList->PrimWriteVtx( ImVec2( center.x + vertex._nx * radius, center.y + vertex._ny * radius ), whiteUV, vertex._color );
        }
        for ( int32 segment = 0; segment < kSegmentCount; ++segment )
        {
            const int32 next = ( segment + 1 ) % kSegmentCount;
            pDrawList->PrimWriteIdx( baseIndex );
            pDrawList->PrimWriteIdx( static_cast<ImDrawIdx>( baseIndex + 1 + segment ) );
            pDrawList->PrimWriteIdx( static_cast<ImDrawIdx>( baseIndex + 1 + next ) );
        }
        for ( int32 ring = 1; ring < kRingCount; ++ring )
        {
            const int32 inner = 1 + ( ring - 1 ) * kSegmentCount;
            const int32 outer = 1 + ring * kSegmentCount;
            for ( int32 segment = 0; segment < kSegmentCount; ++segment )
            {
                const int32 next = ( segment + 1 ) % kSegmentCount;
                pDrawList->PrimWriteIdx( static_cast<ImDrawIdx>( baseIndex + inner + segment ) );
                pDrawList->PrimWriteIdx( static_cast<ImDrawIdx>( baseIndex + outer + segment ) );
                pDrawList->PrimWriteIdx( static_cast<ImDrawIdx>( baseIndex + outer + next ) );
                pDrawList->PrimWriteIdx( static_cast<ImDrawIdx>( baseIndex + inner + segment ) );
                pDrawList->PrimWriteIdx( static_cast<ImDrawIdx>( baseIndex + outer + next ) );
                pDrawList->PrimWriteIdx( static_cast<ImDrawIdx>( baseIndex + inner + next ) );
            }
        }

        _model.recordPreviewDrawn( _previewRedMinusBlue );
    }

    void MaterialPanel::populatePreviewScene( Scene& scene )
    {
        _model.populateScene( scene );
        getPreviewViewport().frameSphere( float3{ 0.0f, 0.0f, 0.0f }, MaterialViewModel::kPreviewSphereRadius );
    }

    void MaterialPanel::syncPreviewSubjectMaterial()
    {
        if ( isDocumentLoadFailed() )
            return;
        _model.syncPreviewSubject( getPreviewScene(), getLoadedAssetPath() );
    }

    void MaterialPanel::applyLivePreview()
    {
        _model.applyLivePreview( getLoadedAssetPath() );
    }

    bool MaterialPanel::saveDocument( AssetWriter& writer )
    {
        return _model.saveDocument( writer, getLoadedAssetPath() );
    }

    ToolAssetLoadResult MaterialPanel::loadDocument( string_view path )
    {
        return loadModelDocument( _model, path );
    }

    string MaterialPanel::captureDocumentText() const
    {
        return _model.captureText();
    }

    bool MaterialPanel::applyDocumentText( string_view text )
    {
        return _model.applyText( text, getLoadedAssetPath() );
    }
} // namespace sw::editor
