#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/AnimationGraphLayerEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"

#include "Editor/Base/EditorNaming.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Data/Content/AssetID.h"

namespace sw::editor
{
    namespace
    {
        struct AnimationGraphLayerEditModelInternal
        {
            /** @brief 스켈레톤을 고르지 않은 마스크의 첫 항목입니다. 빈 이름은 저장 · 되돌리기 글이 읽히지 않아 새 항목임이 드러나는 이름을 쓴다(파라미터의 `NewFloat` 과 같다). */
            static constexpr const utf8* kNewBoneName = "NewBone";
            /** @brief 클립 상태가 없는 그래프에서 새 레이어가 처음 가리키는 클립입니다. 까닭은 `kNewBoneName` 과 같다. */
            static constexpr const utf8* kNewClipName = "NewClip";

            /** @brief 새 레이어의 클립입니다. 그래프의 첫 클립 상태이고, 없으면 `kNewClipName` 입니다. */
            static hashed_string findFirstClipName( const AnimationGraphAsset& graph )
            {
                for ( const AnimationGraphNode& node : graph._listNode )
                {
                    const bool bClipState = node.hasBlendSpace() == false && node.hasPoseNode() == false && node._name.empty() == false;
                    if ( bClipState )
                        return hashed_string( node._name );
                }
                return hashed_string( kNewClipName );
            }
        };
    } // namespace

    int32 AnimationGraphLayerEditModel::addLayer( AnimationGraphAsset& inoutGraph )
    {
        using Internal = AnimationGraphLayerEditModelInternal;
        AnimationGraphLayerDef layer{};
        layer._name     = EditorNaming::makeUniqueInterned( "Layer", "", [&inoutGraph]( const hashed_string& name )
        { return inoutGraph.findLayer( name ) != nullptr; } );
        layer._clipName = Internal::findFirstClipName( inoutGraph );
        inoutGraph._listLayer.push_back( layer );
        return static_cast<int32>( inoutGraph._listLayer.size() ) - 1;
    }

    int32 AnimationGraphLayerEditModel::moveLayer( AnimationGraphAsset& inoutGraph, int32 index, int32 step )
    {
        const int32 count          = static_cast<int32>( inoutGraph._listLayer.size() );
        const int32 target         = index + step;
        const bool  bIndexInRange  = 0 <= index && index < count;
        const bool  bTargetInRange = 0 <= target && target < count;
        if ( bIndexInRange == false || bTargetInRange == false )
            return index;
        std::swap( inoutGraph._listLayer[static_cast<size_t>( index )], inoutGraph._listLayer[static_cast<size_t>( target )] );
        return target;
    }

    bool AnimationGraphLayerEditModel::removeLayer( AnimationGraphAsset& inoutGraph, int32 index )
    {
        const bool bInRange = VectorUtil::isValidIndex( inoutGraph._listLayer, index );
        if ( bInRange == false )
            return false;
        VectorUtil::removeAt( inoutGraph._listLayer, index );
        return true;
    }

    bool AnimationGraphLayerEditModel::renameMask( AnimationGraphAsset& inoutGraph, AnimationBoneMaskDef& inoutMask, const hashed_string& name )
    {
        if ( name == inoutMask._name )
            return false;
        if ( name.empty() || inoutGraph.findBoneMask( name ) != nullptr )
        {
            SW_LOG_WARNING_ID( "AnimationGraphLayers.BoneMaskNameEmpty", "Bone mask name '%#' is empty or already used - the name stays '%#'", name.c_str(), inoutMask._name.c_str() );
            return false;
        }
        for ( AnimationGraphLayerDef& layer : inoutGraph._listLayer )
        {
            if ( layer._maskName == inoutMask._name )
                layer._maskName = name;
        }
        inoutMask._name = name;
        return true;
    }

    int32 AnimationGraphLayerEditModel::addMask( AnimationGraphAsset& inoutGraph, const hashed_string& firstBoneName )
    {
        AnimationBoneMaskDef mask{};
        mask._name = EditorNaming::makeUniqueInterned( "Mask", "", [&inoutGraph]( const hashed_string& name )
        { return inoutGraph.findBoneMask( name ) != nullptr; } );
        addMaskEntry( mask, firstBoneName );
        inoutGraph._listBoneMask.push_back( std::move( mask ) );
        return static_cast<int32>( inoutGraph._listBoneMask.size() ) - 1;
    }

    void AnimationGraphLayerEditModel::addMaskEntry( AnimationBoneMaskDef& inoutMask, const hashed_string& firstBoneName )
    {
        if ( inoutMask._listEntry.empty() == false )
        {
            const AnimationBoneMaskDef::Entry last = inoutMask._listEntry.back(); // push_back 이 저장소를 옮길 수 있어 값으로 먼저 뜬다
            inoutMask._listEntry.push_back( last );
            return;
        }
        AnimationBoneMaskDef::Entry entry{};
        entry._bone   = firstBoneName.empty() ? hashed_string( AnimationGraphLayerEditModelInternal::kNewBoneName ) : firstBoneName;
        entry._weight = 1.0f;
        inoutMask._listEntry.push_back( entry );
    }

    const AnimationGraphLayerDef* AnimationGraphLayerEditModel::findLayerUsingMask( const AnimationGraphAsset& graph, const hashed_string& maskName )
    {
        return VectorUtil::findBy<&AnimationGraphLayerDef::_maskName>( graph._listLayer, maskName );
    }

    bool AnimationGraphLayerEditModel::removeMask( AnimationGraphAsset& inoutGraph, int32 index )
    {
        const bool bInRange = VectorUtil::isValidIndex( inoutGraph._listBoneMask, index );
        if ( bInRange == false || findLayerUsingMask( inoutGraph, inoutGraph._listBoneMask[static_cast<size_t>( index )]._name ) != nullptr )
            return false;
        VectorUtil::removeAt( inoutGraph._listBoneMask, index );
        return true;
    }

    BoneMaskPresetResult AnimationGraphLayerEditModel::applyMaskPreset( AnimationBoneMaskDef& inoutMask, string_view presetPath )
    {
        if ( presetPath.empty() )
        {
            inoutMask._filePath.clear();
            return BoneMaskPresetResult::Embedded;
        }
        AnimationBoneMaskDef loaded{};
        loaded._name = inoutMask._name;
        if ( loaded.loadFromAsset( AssetID{ presetPath } ) == false )
        {
            SW_LOG_WARNING_ID( "AnimationGraphLayers.BoneMaskPresetCould", "Bone mask preset '%#' could not be read - the mask is unchanged", presetPath );
            return BoneMaskPresetResult::Failed;
        }
        inoutMask = std::move( loaded );
        return BoneMaskPresetResult::Loaded;
    }
} // namespace sw::editor
