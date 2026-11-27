#include "pch.h"

#include "Engine/Physics/Asset/PhysicsAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    bool PhysicsAsset::loadFromAsset( const AssetID& assetID )
    {
        return ReflectedXMLFile::loadAsset( assetID, *this, ReflectedXMLReadOptions{ &_baseID, nullptr } );
    }

    bool PhysicsAsset::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return ReflectedXMLFile::loadAssetFromDetachedText( xmlText, sourceName, *this, ReflectedXMLReadOptions{ &_baseID, nullptr } );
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
        for ( size_t bodyIndex = 0; bodyIndex < _listBody.size(); ++bodyIndex )
        {
            const PhysicsAssetBodyDef& body = _listBody[bodyIndex];
            if ( body._bone.empty() )
            {
                context.addError( "PhysicsAsset.BodyNoBoneName", "body %# has no bone name", bodyIndex );
            }
            if ( body._listShape.empty() )
            {
                context.addError( "PhysicsAsset.BodyNoShape", "body '%#' has no shape", body._bone.c_str() );
            }
            for ( size_t otherIndex = bodyIndex + 1; otherIndex < _listBody.size(); ++otherIndex )
            {
                if ( _listBody[otherIndex]._bone == body._bone )
                {
                    context.addError( "PhysicsAsset.BoneTwoBodies", "bone '%#' has two bodies", body._bone.c_str() );
                }
            }
        }
        for ( const PhysicsAssetPairDef& pair : _listDisabledPair )
        {
            if ( findBodyIndex( pair._boneA ).has_value() == false || findBodyIndex( pair._boneB ).has_value() == false )
            {
                context.addError( "PhysicsAsset.DisabledPairNamesBone", "disabled pair '%#' - '%#' names a bone without a body", pair._boneA.c_str(), pair._boneB.c_str() );
            }
        }
        if ( _partialRootBone.empty() == false && findBodyIndex( _partialRootBone ).has_value() == false )
        {
            context.addError( "PhysicsAsset.PartialRootBoneNoBody", "partial root bone '%#' has no body", _partialRootBone.c_str() );
        }
    }

    bool PhysicsAsset::validateAgainstSkeleton( span<const hashed_string> listBoneName, string_view sourceName ) const
    {
        bool bValid = true;
        for ( const PhysicsAssetBodyDef& body : _listBody )
        {
            bool bFound = false;
            for ( const hashed_string& boneName : listBoneName )
            {
                if ( boneName == body._bone )
                {
                    bFound = true;
                    break;
                }
            }
            if ( bFound == false )
            {
                SW_LOG_ERROR_ID( "PhysicsAsset.BoneNotSkeleton", "%#: bone '%#' is not in the skeleton", sourceName, body._bone.c_str() );
                bValid = false;
            }
        }
        return bValid;
    }

    optional<uint32> PhysicsAsset::findBodyIndex( const hashed_string& bone ) const
    {
        return VectorUtil::findIndexBy<&PhysicsAssetBodyDef::_bone, uint32>( _listBody, bone );
    }

    SW_SHARED_ASSET_CACHE( PhysicsAsset, PhysicsAsset, PhysicsAsset::kAssetType.withLoader( AssetTypeLoader::of<PhysicsAsset>( MemoryTag::Physics ) ) );
} // namespace sw
