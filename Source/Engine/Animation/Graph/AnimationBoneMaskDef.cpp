#include "pch.h"

#include "Engine/Animation/Graph/AnimationBoneMaskDef.h"

#include "Core/Base/Constants.h"
#include "Core/Base/ReadResult.h"
#include "Core/Log/Logger.h"

#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool AnimationBoneMaskDef::assignEntries( const AnimationBoneMaskRootParams& params, ValidationContext& context )
    {
        _listEntry.clear();
        for ( const AnimationBoneMaskEntryParams& root : params._listRoot )
        {
            _listEntry.push_back( AnimationBoneMaskEntry{ root._bone, root._weight, SW_TRUE } );
        }
        for ( const AnimationBoneMaskEntryParams& bone : params._listBone )
        {
            _listEntry.push_back( AnimationBoneMaskEntry{ bone._bone, bone._weight, SW_FALSE } );
        }
        if ( _listEntry.empty() )
        {
            context.addError( "AnimationBoneMask.BoneMaskNeitherRoots", "bone mask '%#' has neither 'roots' nor 'bones'", _name.c_str() );
            return false;
        }
        return true;
    }

    bool AnimationBoneMaskDef::loadFromAsset( const AssetID& assetID )
    {
        // 새 값에 읽고 성공할 때만 옮긴다 — 다시 읽기가 실패해도 지금 마스크가 남는다
        return StagedRead::into( *this, [&]( AnimationBoneMaskDef& staged )
        {
            staged._name           = _name; // 그래프가 적은 이름이다. 파일에는 없다
            const string_view path = assetID.view();
            ValidationContext context( path );
            XMLDocument       doc;
            if ( path.empty() || doc.loadAsset( assetID ) == false )
            {
                context.addError( "AnimationBoneMask.BoneMaskFileCould", "the bone mask file could not be read" );
                return context.report();
            }
            const XMLNode root = doc.getRoot( "AnimationBoneMaskDef" );
            if ( root.isValid() == false )
            {
                context.addError( "AnimationBoneMask.BoneMaskFileMust", "the bone mask file must be an <AnimationBoneMaskDef> element" );
                return context.report();
            }
            const auto [params, bRead] = XMLFields::readProperties<AnimationBoneMaskRootParams>( root, context );
            const bool bAssigned       = bRead && staged.assignEntries( params, context );
            if ( context.report() == false || bAssigned == false )
                return false;
            staged._filePath = string{ path };
            return true;
        } );
    }

    AnimationBoneMaskRootParams AnimationBoneMaskDef::makeParams() const
    {
        AnimationBoneMaskRootParams params;
        for ( const AnimationBoneMaskEntry& entry : _listEntry )
        {
            AnimationBoneMaskEntryParams entryParams;
            entryParams._bone   = entry._bone;
            entryParams._weight = entry._weight;
            ( entry._bPropagate == SW_TRUE ? params._listRoot : params._listBone ).push_back( entryParams );
        }
        return params;
    }

    bool AnimationBoneMaskDef::computeBoneWeights( const Skeleton& skeleton, vector<float32>& outListWeight ) const
    {
        const uint32 boneCount = skeleton.getBoneCount();
        outListWeight.assign( boneCount, 0.0f );
        // 본마다 그 본에서 시작하는 root 의 가중치다(-1 은 root 가 아님).
        vector<float32>          listRootWeight( boneCount, -1.0f );
        vector<optional<uint32>> listSingleBone( _listEntry.size() ); // 퍼뜨리지 않는 항목의 본(퍼뜨리는 항목은 없음)
        for ( size_t entryIndex = 0; entryIndex < _listEntry.size(); ++entryIndex )
        {
            const AnimationBoneMaskEntry& entry     = _listEntry[entryIndex];
            const optional<uint32>        boneIndex = skeleton.findBoneIndex( entry._bone );
            if ( boneIndex.has_value() == false )
            {
                SW_LOG_ERROR_ID( "AnimationBoneMask.BoneMaskNamesBone", "Bone mask '%#' names bone '%#' that is not in the skeleton", _name.c_str(), entry._bone.c_str() );
                outListWeight.assign( boneCount, 0.0f );
                return false;
            }
            if ( entry._bPropagate == SW_TRUE )
                listRootWeight[*boneIndex] = entry._weight;
            else
                listSingleBone[entryIndex] = boneIndex;
        }
        // 부모가 자식보다 앞이므로 한 번 훑으면 root 의 값이 자손에 퍼진다(가까운 root 가 이긴다).
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const int32 parentIndex = skeleton.getBone( boneIndex )._parentIndex;
            if ( listRootWeight[boneIndex] >= 0.0f )
                outListWeight[boneIndex] = listRootWeight[boneIndex];
            else if ( parentIndex >= 0 )
                outListWeight[boneIndex] = outListWeight[static_cast<uint32>( parentIndex )];
        }
        for ( size_t entryIndex = 0; entryIndex < _listEntry.size(); ++entryIndex )
        {
            if ( listSingleBone[entryIndex].has_value() )
                outListWeight[*listSingleBone[entryIndex]] = _listEntry[entryIndex]._weight;
        }
        return true;
    }

    SW_ASSET_TYPE( AnimationBoneMaskDef, AnimationBoneMaskDef::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<AnimationBoneMaskDef>( MemoryTag::Animation ) ) );
} // namespace sw
