#include "pch.h"

#include "Engine/World/Physics/Asset/PhysicsAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool PhysicsAsset::loadFromAsset( const AssetID& assetID )
    {
        return ReflectedXMLFile::loadAsset( assetID, *this, ReflectedXMLReadParams{ &_baseID, nullptr } );
    }

    bool PhysicsAsset::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return ReflectedXMLFile::loadAssetFromDetachedText( xmlText, sourceName, *this, ReflectedXMLReadParams{ &_baseID, nullptr } );
    }

    bool PhysicsAsset::saveToFile( const AbsolutePath& absPath ) const
    {
        if ( ValidationContext::validateAndReport( *this, absPath.str() ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsAsset.NotSaved", "%#: physics asset not saved - it does not pass validation", absPath.str() );
            return false;
        }
        return _baseID.empty() ? ReflectedXMLFile::saveDesc( absPath, *this ) : ReflectedXMLFile::saveDescAsChild( absPath, *this, AssetID{ _baseID } );
    }

    void PhysicsAsset::validate( ValidationContext& context ) const
    {
        // 뼈 집합 하나로 겹침 · 쌍 · 부분 뿌리를 본다 — 뼈마다 목록을 훑으면 바디 수의 제곱이다.
        unordered_set<hashed_string> boneSet;
        for ( size_t bodyIndex = 0; bodyIndex < _bodyList.size(); ++bodyIndex )
        {
            const PhysicsAssetBodyDef& body = _bodyList[bodyIndex];
            if ( body._bone.empty() )
                context.addError( "PhysicsAsset.BodyNoBoneName", "body %# has no bone name", bodyIndex );
            if ( body._shapeList.empty() )
                context.addError( "PhysicsAsset.BodyNoShape", "body '%#' has no shape", body._bone.c_str() );
            if ( boneSet.insert( body._bone ).second == false )
                context.addError( "PhysicsAsset.BoneTwoBodies", "bone '%#' has two bodies", body._bone.c_str() );
        }
        for ( const PhysicsAssetPairDef& pair : _disabledPairs )
        {
            if ( boneSet.count( pair._boneA ) == 0 || boneSet.count( pair._boneB ) == 0 )
                context.addError( "PhysicsAsset.DisabledPairNamesBone", "disabled pair '%#' - '%#' names a bone without a body", pair._boneA.c_str(), pair._boneB.c_str() );
        }
        if ( _partialRootBone.empty() == false && boneSet.count( _partialRootBone ) == 0 )
            context.addError( "PhysicsAsset.PartialRootBoneNoBody", "partial root bone '%#' has no body", _partialRootBone.c_str() );
    }

    bool PhysicsAsset::validateAgainstSkeleton( span<const hashed_string> boneNames, string_view sourceName ) const
    {
        bool                         bValid = true;
        unordered_set<hashed_string> skeletonBoneSet; // 바디마다 뼈 이름표를 훑지 않는다
        skeletonBoneSet.reserve( boneNames.size() );
        for ( const hashed_string& boneName : boneNames )
        {
            skeletonBoneSet.insert( boneName );
        }
        for ( const PhysicsAssetBodyDef& body : _bodyList )
        {
            if ( skeletonBoneSet.count( body._bone ) == 0 )
            {
                SW_LOG_ERROR_ID( "PhysicsAsset.BoneNotSkeleton", "%#: bone '%#' is not in the skeleton", sourceName, body._bone.c_str() );
                bValid = false;
            }
        }
        return bValid;
    }

    optional<uint32> PhysicsAsset::findBodyIndex( const hashed_string& bone ) const
    {
        return VectorUtil::findIndexBy<&PhysicsAssetBodyDef::_bone, uint32>( _bodyList, bone );
    }

    SW_SHARED_ASSET_CACHE( PhysicsAsset, PhysicsAsset, PhysicsAsset::kAssetType.withLoader( AssetTypeLoader::of<PhysicsAsset>( MemoryTag::Physics ) ) );
} // namespace sw
