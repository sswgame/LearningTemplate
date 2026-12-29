#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Panels/Asset/Animation/AnimationGraphPanel.h"
#include "Editor/Panels/Asset/Animation/Model/AnimationGraphLayerEditModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct AnimationGraphLayerEditorInternal
        {
            static constexpr int32   kMoveUp               = -1; ///< 레이어 목록에서 한 칸 위로
            static constexpr float32 kBoneColumnWeight     = 3.0f;
            static constexpr float32 kWeightBarTopRatio    = 0.2f;
            static constexpr float32 kWeightBarBottomRatio = 0.8f;

            /** @brief 계층 보기가 보이는 본 줄 수입니다(그 아래는 스크롤). */
            static constexpr float32 kBoneTreeLines = 12.0f;
            /** @brief 가중치 막대의 폭(글자 칸)입니다. */
            static constexpr float32 kWeightBarColumns = 4.0f;
        };
    } // namespace

    AnimationGraphPanel::LayerEditor::LayerEditor()
        : _textDraft{}
        , _selectedLayer{}
        , _selectedMask{}
        , _skeletonPath{}
        , _pSkeleton{}
        , _listBoneRow{}
        , _builtMaskKey{ 0 }
        , _listMissingBone{}
        , _selectedBone{}
        , _paintWeight{ 1.0f }
    {
    }

    void AnimationGraphPanel::LayerEditor::clearSelection()
    {
        _selectedLayer.clear();
        _selectedMask.clear();
        _selectedBone = hashed_string{};
        _textDraft.reset();
    }

    const utf8* AnimationGraphPanel::LayerEditor::draw( AnimationGraphAsset& inoutGraph )
    {
        // 다른 문서 · Undo 로 목록이 줄었으면 고른 순번을 놓는다.
        if ( _selectedLayer.isActiveInRange( inoutGraph._listLayer.size() ) == false )
            _selectedLayer.clear();
        if ( _selectedMask.isActiveInRange( inoutGraph._listBoneMask.size() ) == false )
            _selectedMask.clear();
        const utf8* pLayerEdit = drawLayers( inoutGraph );
        const utf8* pMaskEdit  = drawBoneMasks( inoutGraph );
        return pLayerEdit != nullptr ? pLayerEdit : pMaskEdit;
    }

    const utf8* AnimationGraphPanel::LayerEditor::drawLayers( AnimationGraphAsset& inoutGraph )
    {
        const utf8* pEdit = drawLayerList( inoutGraph );

        vector<AnimationGraphLayerDef>& listLayer = inoutGraph._listLayer;
        if ( _selectedLayer.isActiveInRange( listLayer.size() ) == false )
            return pEdit;
        AnimationGraphLayerDef& layer = listLayer[static_cast<size_t>( _selectedLayer.get() )];
        {
            const ScopedEditorID idScope( "layerDetail" );
            drawLayerIdentityRows( inoutGraph, layer, pEdit );
            drawLayerBlendRows( inoutGraph, layer, pEdit );
        }
        return pEdit;
    }

    const utf8* AnimationGraphPanel::LayerEditor::drawLayerList( AnimationGraphAsset& inoutGraph )
    {
        const utf8*                     pEdit     = nullptr;
        vector<AnimationGraphLayerDef>& listLayer = inoutGraph._listLayer;
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Layers" ) );
        if ( listLayer.empty() )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAnimationGraph", "NoLayersHint" ) );
        for ( size_t index = 0; index < listLayer.size(); ++index )
        {
            const AnimationGraphLayerDef&           layer = listLayer[index];
            fixed_string<constant::buffer::kMax128> label;
            formatstring( label, "%#  (%#, %#)", layer._name.c_str(), layer._slotName.empty() ? layer._clipName.c_str() : layer._slotName.c_str(),
                          layer._maskName.empty() ? "all bones" : layer._maskName.c_str() );
            const ScopedEditorID idScope( static_cast<int32>( index ) );
            if ( EditorWidgets::drawSelectable( { label.c_str(), _selectedLayer.isSelected( static_cast<int32>( index ) ) } ) )
                _selectedLayer.select( static_cast<int32>( index ) );
            EditorAutomationTags::recordFormat( "animationGraph.layer.%#", static_cast<uint64>( index ) );
        }

        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "AddLayer" ) } ) )
        {
            _selectedLayer.select( AnimationGraphLayerEditModel::addLayer( inoutGraph ) );
            pEdit = "Add Animation Layer";
        }
        EditorAutomationTags::record( "animationGraph.layer.add" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "AddLayerTip" ) );
        const int32 layerCount = static_cast<int32>( listLayer.size() );
        const bool  bSelected  = _selectedLayer.isActiveInRange( listLayer.size() );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bSelected == false );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Remove" ), "Remove##layer" ) } ) &&
                 AnimationGraphLayerEditModel::removeLayer( inoutGraph, _selectedLayer.get() ) )
            {
                _selectedLayer.clear();
                pEdit = "Remove Animation Layer";
            }
            EditorAutomationTags::record( "animationGraph.layer.remove" );
            // 레이어는 적은 순서대로 얹으므로 순서가 결과를 바꾼다(뒤의 레이어가 위다).
            {
                const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( bSelected == false || _selectedLayer.isSelected( 0 ) );
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::arrow( "##layerUp", ImGuiDir_Up ) ) )
                {
                    _selectedLayer.select( AnimationGraphLayerEditModel::moveLayer( inoutGraph, _selectedLayer.get(), AnimationGraphLayerEditorInternal::kMoveUp ) );
                    pEdit = "Reorder Animation Layers";
                }
            }
            {
                const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( bSelected == false || _selectedLayer.get() + 1 >= layerCount );
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::arrow( "##layerDown", ImGuiDir_Down ) ) )
                {
                    _selectedLayer.select( AnimationGraphLayerEditModel::moveLayer( inoutGraph, _selectedLayer.get(), 1 ) );
                    pEdit = "Reorder Animation Layers";
                }
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerOrderTip" ) );
        return pEdit;
    }

    void AnimationGraphPanel::LayerEditor::drawLayerIdentityRows( AnimationGraphAsset& inoutGraph, AnimationGraphLayerDef& inoutLayer, const utf8*& pInoutEdit )
    {
        string committed;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Name" ) );
        if ( EditorWidgets::drawCommittedText( "##layerName", _textDraft, inoutLayer._name.view(), committed ) )
        {
            const hashed_string name( committed.c_str() );
            const bool          bTaken = name != inoutLayer._name && inoutGraph.findLayer( name ) != nullptr;
            if ( committed.empty() || bTaken )
            {
                SW_LOG_WARNING_ID( "AnimationGraphLayers.LayerNameEmptyAlready", "Layer name '%#' is empty or already used - the name stays '%#'", committed.c_str(), inoutLayer._name.c_str() );
            }
            else if ( name != inoutLayer._name )
            {
                inoutLayer._name = name;
                pInoutEdit       = "Rename Animation Layer";
            }
        }
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Clip" ) );
        if ( EditorWidgets::drawCommittedText( "##layerClip", _textDraft, inoutLayer._clipName.view(), committed ) )
        {
            if ( committed.empty() )
            {
                SW_LOG_WARNING_ID( "AnimationGraphLayers.LayerNeedsClipClip", "A layer needs a clip or a slot - the clip stays '%#'", inoutLayer._clipName.c_str() );
            }
            else
            {
                inoutLayer._clipName = hashed_string( committed.c_str() );
                inoutLayer._slotName = hashed_string{}; // 레이어는 클립과 슬롯 중 하나만 든다
                pInoutEdit           = "Edit Animation Layer";
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerClipTip" ) );
        EditorWidgets::drawPropertyRowLabel( "Slot" );
        if ( EditorWidgets::drawCommittedText( "##layerSlot", _textDraft, inoutLayer._slotName.view(), committed ) && committed.empty() == false )
        {
            inoutLayer._slotName = hashed_string( committed.c_str() );
            inoutLayer._clipName = hashed_string{};
            pInoutEdit           = "Edit Animation Layer";
        }

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Mask" ) );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##layerMask", inoutLayer._maskName.empty() ? "(all bones)" : inoutLayer._maskName.c_str() ) )
        {
            if ( EditorWidgets::drawSelectable( { "(all bones)", inoutLayer._maskName.empty() } ) )
            {
                inoutLayer._maskName = hashed_string{};
                pInoutEdit           = "Edit Animation Layer";
            }
            for ( const AnimationBoneMaskDef& mask : inoutGraph._listBoneMask )
            {
                if ( EditorWidgets::drawSelectable( { mask._name.c_str(), inoutLayer._maskName == mask._name } ) )
                {
                    inoutLayer._maskName = mask._name;
                    pInoutEdit           = "Edit Animation Layer";
                }
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerMaskTip" ) );
    }

    void AnimationGraphPanel::LayerEditor::drawLayerBlendRows( const AnimationGraphAsset& graph, AnimationGraphLayerDef& inoutLayer, const utf8*& pInoutEdit )
    {
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Weight" ) );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##layerWeight" ), &inoutLayer._weight, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            pInoutEdit = "Edit Animation Layer";
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerWeightTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "WeightParam" ) );
        if ( ParameterEditor::drawPicker( "##layerWeightParam", "animationGraph.layer.weightParam", graph, inoutLayer._weightParameter, AnimationParameterType::Float,
                                          AnimationParameterType::Float, true ) )
            pInoutEdit = "Edit Animation Layer";
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerWeightParamTip" ) );

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Blend" ) );
        if ( EditorWidgets::comboEnum( SW_WIDGET_ID( "##layerBlend" ), inoutLayer._blend ) )
            pInoutEdit = "Edit Animation Layer";
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerBlendTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Loop" ) );
        bool bLoop = inoutLayer._loopMode == LoopMode::Loop; // 체크 상자는 Once · Loop 둘만 고른다(레이어는 왕복을 못 한다)
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##layerLoop", &bLoop } ) )
        {
            inoutLayer._loopMode = bLoop ? LoopMode::Loop : LoopMode::Once;
            pInoutEdit           = "Edit Animation Layer";
        }
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "HalfLife" ) );
        (void)EditorWidgets::dragDuration( SW_WIDGET_ID( "##layerHalfLife" ), inoutLayer._halfLife, Duration::zero(), Duration::fromSeconds( 2 ), inoutLayer._halfLife > Duration::zero() ? "%.2f s" : "(immediate)" );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            pInoutEdit = "Edit Animation Layer";
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerHalfLifeTip" ) );
    }

    const utf8* AnimationGraphPanel::LayerEditor::drawBoneMasks( AnimationGraphAsset& inoutGraph )
    {
        const utf8* pEdit = drawMaskList( inoutGraph );

        vector<AnimationBoneMaskDef>& listMask = inoutGraph._listBoneMask;
        if ( _selectedMask.isActiveInRange( listMask.size() ) == false )
            return pEdit;
        AnimationBoneMaskDef& mask = listMask[static_cast<size_t>( _selectedMask.get() )];
        {
            const ScopedEditorID idScope( "maskDetail" );
            drawMaskSourceRows( inoutGraph, mask, pEdit );
            drawMaskEntries( mask, pEdit );
            drawMaskHierarchy( mask, pEdit );
        }
        return pEdit;
    }

    const utf8* AnimationGraphPanel::LayerEditor::drawMaskList( AnimationGraphAsset& inoutGraph )
    {
        const utf8*                   pEdit    = nullptr;
        vector<AnimationBoneMaskDef>& listMask = inoutGraph._listBoneMask;
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "BoneMasks" ) );
        if ( listMask.empty() )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAnimationGraph", "NoBoneMasksHint" ) );
        for ( size_t index = 0; index < listMask.size(); ++index )
        {
            const AnimationBoneMaskDef&             mask = listMask[index];
            fixed_string<constant::buffer::kMax128> label;
            formatstring( label, "%#  (bones %#%#)", mask._name.c_str(), static_cast<uint64>( mask._listEntry.size() ),
                          mask._filePath.empty() ? "" : ", preset" );
            const ScopedEditorID idScope( static_cast<int32>( index ) );
            if ( EditorWidgets::drawSelectable( { label.c_str(), _selectedMask.isSelected( static_cast<int32>( index ) ) } ) )
                _selectedMask.select( static_cast<int32>( index ) );
            EditorAutomationTags::recordFormat( "animationGraph.mask.%#", static_cast<uint64>( index ) );
        }

        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "AddMask" ) } ) )
        {
            _selectedMask.select( AnimationGraphLayerEditModel::addMask( inoutGraph, getRootBoneName() ) );
            pEdit = "Add Bone Mask";
        }
        EditorAutomationTags::record( "animationGraph.mask.add" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "AddBoneMaskTip" ) );
        const bool                    bSelected = _selectedMask.isActiveInRange( listMask.size() );
        const AnimationGraphLayerDef* pUser =
            bSelected ? AnimationGraphLayerEditModel::findLayerUsingMask( inoutGraph, listMask[static_cast<size_t>( _selectedMask.get() )]._name ) : nullptr;
        // 레이어가 쓰는 마스크를 지우면 저장한 그래프가 로드 오류가 된다 — 그 레이어의 마스크를 먼저 바꾼다.
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bSelected == false || pUser != nullptr );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Remove" ), "Remove##mask" ) } ) && AnimationGraphLayerEditModel::removeMask( inoutGraph, _selectedMask.get() ) )
            {
                _selectedMask.clear();
                pEdit = "Remove Bone Mask";
            }
        }
        EditorAutomationTags::record( "animationGraph.mask.remove" );
        if ( pUser != nullptr && EditorWidgets::isTooltipHovered() )
            EditorWidgets::showTooltip( SW_LOCKEYFORMAT( "EdFormat", "UsedByLayer", TextArgumentList().addText( "layer", pUser->_name.c_str() ) ).c_str() );
        return pEdit;
    }

    void AnimationGraphPanel::LayerEditor::drawMaskSourceRows( AnimationGraphAsset& inoutGraph, AnimationBoneMaskDef& inoutMask, const utf8*& pInoutEdit )
    {
        string committed;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Name" ) );
        if ( EditorWidgets::drawCommittedText( "##maskName", _textDraft, inoutMask._name.view(), committed ) && AnimationGraphLayerEditModel::renameMask( inoutGraph, inoutMask, hashed_string( committed.c_str() ) ) )
            pInoutEdit = "Rename Bone Mask";

        // 프리셋 파일을 고르면 그 파일을 읽어 항목을 채우고, 비우면 지금 항목을 그래프에 바로 적는다.
        string presetPath = inoutMask._filePath;
        if ( EditorWidgets::drawAssetSlot( SW_LOCKEY( "EdWidget", "Preset" ), presetPath, ".bonemask.xml" ) )
        {
            const BoneMaskPresetResult result = AnimationGraphLayerEditModel::applyMaskPreset( inoutMask, presetPath );
            if ( result == BoneMaskPresetResult::Embedded )
                pInoutEdit = "Embed Bone Mask";
            else if ( result == BoneMaskPresetResult::Loaded )
                pInoutEdit = "Use Bone Mask Preset";
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "BoneMaskPresetTip" ) );
    }

    void AnimationGraphPanel::LayerEditor::drawMaskEntries( AnimationBoneMaskDef& inoutMask, const utf8*& pInoutEdit )
    {
        // 프리셋의 항목은 그 파일이 원본이다 — 여기서 고치면 저장할 때 버려지므로 보이기만 한다.
        const bool bPreset = inoutMask._filePath.empty() == false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bPreset );
            string                   committed;
            size_t                   removeIndex = inoutMask._listEntry.size();
            if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##maskEntries",
                                                                                  {
                                                                                      EditorWidgets::TableColumn::stretch( "Bone", AnimationGraphLayerEditorInternal::kBoneColumnWeight ),
                                                                                      EditorWidgets::TableColumn::stretch( "Weight", 2.0f ),
                                                                                      {"Children", ImGuiTableColumnFlags_WidthFixed},
                                                                                      {"##remove", ImGuiTableColumnFlags_WidthFixed}
            },
                                                                                  ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg ) )
            {
                for ( size_t entryIndex = 0; entryIndex < inoutMask._listEntry.size(); ++entryIndex )
                {
                    AnimationBoneMaskDef::Entry& entry = inoutMask._listEntry[entryIndex];
                    const ScopedEditorID         idScope( static_cast<int32>( entryIndex ) );
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    if ( EditorWidgets::drawCommittedText( "##bone", _textDraft, entry._bone.view(), committed ) )
                    {
                        if ( committed.empty() )
                        {
                            SW_LOG_WARNING_ID( "AnimationGraphLayers.BoneMaskEntryNeeds", "A bone mask entry needs a bone name - it stays '%#'", entry._bone.c_str() );
                        }
                        else
                        {
                            entry._bone = hashed_string( committed.c_str() );
                            pInoutEdit  = "Edit Bone Mask";
                        }
                    }
                    ImGui::TableNextColumn();
                    EditorWidth::fill().applyToNextItem();
                    EditorWidgets::sliderFloat( SW_WIDGET_ID( "##weight" ), &entry._weight, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
                    if ( ImGui::IsItemDeactivatedAfterEdit() )
                        pInoutEdit = "Edit Bone Mask";
                    ImGui::TableNextColumn();
                    bool bPropagate = entry._bPropagate == SW_TRUE;
                    if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##children", &bPropagate } ) )
                    {
                        entry._bPropagate = bPropagate ? SW_TRUE : SW_FALSE;
                        pInoutEdit        = "Edit Bone Mask";
                    }
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "BoneMaskChildrenTip" ) );
                    ImGui::TableNextColumn();
                    // 항목이 없는 마스크는 로드 오류다 — 마지막 하나는 지우지 못한다.
                    {
                        const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( inoutMask._listEntry.size() <= 1 );
                        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, "x" } ) )
                            removeIndex = entryIndex;
                    }
                }
            }
            if ( removeIndex < inoutMask._listEntry.size() )
            {
                VectorUtil::removeAt( inoutMask._listEntry, removeIndex );
                pInoutEdit = "Edit Bone Mask";
            }
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "AddBone" ) } ) )
            {
                AnimationGraphLayerEditModel::addMaskEntry( inoutMask, getRootBoneName() );
                pInoutEdit = "Edit Bone Mask";
            }
            EditorAutomationTags::record( "animationGraph.mask.addBone" );
        }
    }

    hashed_string AnimationGraphPanel::LayerEditor::getRootBoneName() const
    {
        const bool bHasBone = _pSkeleton != nullptr && _pSkeleton->getBoneCount() > 0;
        return bHasBone ? _pSkeleton->getBone( 0 )._name : hashed_string{};
    }

    void AnimationGraphPanel::LayerEditor::applySkeletonPath()
    {
        const string_view path( _skeletonPath.c_str() );
        _selectedBone = hashed_string{};
        // 읽지 못하면 공유 캐시가 이유를 남긴다 — 계층 보기는 비우고 안내 글을 보인다(빈 스켈레톤으로 보이지 않는다).
        _pSkeleton = path.empty() ? nullptr : SharedAssetCache<Skeleton>::load( path );
    }

    void AnimationGraphPanel::LayerEditor::drawBoneRow( const BoneMaskBoneRow& row, uint32 rowIndex )
    {
        using Internal = AnimationGraphLayerEditorInternal;
        const ScopedEditorID idScope( static_cast<int32>( rowIndex ) );
        const float32        indent    = ImGui::GetStyle().IndentSpacing * static_cast<float32>( row._depth );
        const float32        barWidth  = EditorChrome::measureColumns( Internal::kWeightBarColumns );
        const ImVec2         start     = ImGui::GetCursorScreenPos();
        const float32        height    = ImGui::GetTextLineHeight();
        const float32        barTop    = start.y + height * AnimationGraphLayerEditorInternal::kWeightBarTopRatio;
        const float32        barBottom = start.y + height * AnimationGraphLayerEditorInternal::kWeightBarBottomRatio;
        // 가중치 막대는 데이터라 강조색이다(바탕 칸 위에 값만큼). 이름은 이 본의 항목이면 본문 색, 물려받았거나 닿지 않으면 흐린 색이다.
        ImDrawList* pDrawList = ImGui::GetWindowDrawList();
        pDrawList->AddRectFilled( ImVec2( start.x, barTop ), ImVec2( start.x + barWidth, barBottom ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "FrameBg" ) ) );
        if ( row._weight > 0.0f )
            pDrawList->AddRectFilled( ImVec2( start.x, barTop ), ImVec2( start.x + barWidth * row._weight, barBottom ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Accent" ) ) );
        const bool                              bExplicit = row._source == BoneMaskWeightSource::Subtree || row._source == BoneMaskWeightSource::Bone;
        const int32                             percent   = MathUtil::roundToInt<int32>( row._weight * constant::ratio::kPercent<float32> );
        fixed_string<constant::buffer::kMax128> label;
        formatstring( label, "%#  %#%%", row._bone.c_str(), percent );
        ImGui::SetCursorScreenPos( ImVec2( start.x + barWidth + ImGui::GetStyle().ItemSpacing.x + indent, start.y ) );
        {
            ScopedEditorStyle textColor;
            if ( bExplicit == false )
                textColor.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Text, SW_THEME_COLOR( "Base", "TextMuted" ) } );
            if ( EditorWidgets::drawSelectable( { label.c_str(), _selectedBone == row._bone } ) )
                _selectedBone = row._bone;
        }
        EditorWidgets::drawTooltip( LocalizedText::findEnum( row._source ) );
        EditorAutomationTags::recordFormat( "animationGraph.mask.bone.%#", static_cast<uint64>( rowIndex ) );
    }

    void AnimationGraphPanel::LayerEditor::drawMaskHierarchy( AnimationBoneMaskDef& inoutMask, const utf8*& pInoutEdit )
    {
        using Internal = AnimationGraphLayerEditorInternal;
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "SkeletonView" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Skeleton" ), SW_LOCKEY( "EditorAnimationGraph", "MaskSkeletonTip" ) );
        if ( EditorWidgets::drawAssetPathField( "##maskSkeleton", _skeletonPath, "*.skeleton.xml", ".skeleton.xml", "animationGraph.mask.skeleton" )._bDeactivatedAfterEdit )
            applySkeletonPath();
        if ( _pSkeleton == nullptr )
        {
            _listBoneRow.clear();
            _listMissingBone.clear();
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAnimationGraph", "MaskNoSkeletonHint" ) );
            return;
        }
        // 스켈레톤 · 마스크 항목이 그대로면 펼친 줄도 그대로다 — 마스크를 고른 동안 프레임마다 본 수 × 항목 수를 다시 셈하지 않는다.
        Hasher          maskKey;
        const Skeleton& skeleton = *_pSkeleton;
        maskKey.add( static_cast<uint64>( reinterpret_cast<uintptr_t>( &skeleton ) ) ).add( skeleton.getBoneCount() ).add( inoutMask._name ).add( static_cast<uint32>( inoutMask._listEntry.size() ) );
        for ( const AnimationBoneMaskDef::Entry& entry : inoutMask._listEntry )
        {
            maskKey.add( entry._bone ).add( entry._weight ).add( entry._bPropagate );
        }
        if ( maskKey.finish() != _builtMaskKey || _listBoneRow.empty() )
        {
            BoneMaskHierarchy::rebuild( *_pSkeleton, inoutMask, _listBoneRow, _listMissingBone );
            _builtMaskKey = maskKey.finish();
        }
        // 스켈레톤에 없는 본은 런타임이 마스크를 버리는 오류다 — 색만이 아니라 이름과 함께 알린다.
        if ( _listMissingBone.empty() == false )
        {
            string names;
            StringUtil::appendJoined( names, _listMissingBone, ", ", []( const hashed_string& bone )
            { return bone.c_str(); } );
            const ScopedEditorStyle textColor{
                { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) }
            };
            ImGui::TextWrapped( "%s", SW_LOCKEYFORMAT( "EdFormat", "MaskMissingBones", TextArgumentList().addText( "bones", names.c_str() ) ).c_str() );
        }
        const float32 treeHeight = ImGui::GetTextLineHeightWithSpacing() * Internal::kBoneTreeLines;
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##maskBones", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( treeHeight ) }, ImGuiChildFlags_Borders ) )
        {
            EditorVirtualList virtualList( static_cast<int32>( _listBoneRow.size() ) ); // 보이는 줄만 그린다(본 수백 개 스켈레톤)
            while ( virtualList.step() )
            {
                for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                {
                    drawBoneRow( _listBoneRow[static_cast<size_t>( rowIndex )], static_cast<uint32>( rowIndex ) );
                }
            }
        }

        const BoneMaskBoneRow* pSelected = nullptr;
        for ( const BoneMaskBoneRow& row : _listBoneRow )
        {
            if ( row._bone == _selectedBone )
                pSelected = &row;
        }
        if ( pSelected == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAnimationGraph", "MaskPickBoneHint" ) );
            return;
        }
        ImGui::TextUnformatted( pSelected->_bone.c_str() );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", LocalizedText::findEnum( pSelected->_source ) );
        // 프리셋의 항목은 그 파일이 원본이다 — 칠하면 저장할 때 버려지므로 보이기만 한다.
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( inoutMask._filePath.empty() == false );
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Weight" ) );
            EditorWidgets::sliderFloat( SW_WIDGET_ID( "##paintWeight" ), &_paintWeight, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
            EditorAutomationTags::record( "animationGraph.mask.paintWeight" );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorAnimationGraph", "PaintSubtree" ) } ) && BoneMaskHierarchy::paintWeight( inoutMask, _selectedBone, _paintWeight, BoneMaskPaintScope::Subtree ) )
                pInoutEdit = "Paint Bone Mask";
            EditorAutomationTags::record( "animationGraph.mask.paintSubtree" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "PaintSubtreeTip" ) );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EditorAnimationGraph", "PaintBone" ) } ) && BoneMaskHierarchy::paintWeight( inoutMask, _selectedBone, _paintWeight, BoneMaskPaintScope::Bone ) )
                pInoutEdit = "Paint Bone Mask";
            EditorAutomationTags::record( "animationGraph.mask.paintBone" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "PaintBoneTip" ) );
            const bool bHasEntry = pSelected->_source == BoneMaskWeightSource::Subtree || pSelected->_source == BoneMaskWeightSource::Bone;
            {
                const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( bHasEntry == false );
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Reset" ), "Reset##maskBone" ) } ) && BoneMaskHierarchy::resetBone( inoutMask, _selectedBone ) )
                    pInoutEdit = "Reset Bone Mask Bone";
            }
            EditorAutomationTags::record( "animationGraph.mask.resetBone" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "ResetBoneTip" ) );
        }
    }
} // namespace sw::editor
