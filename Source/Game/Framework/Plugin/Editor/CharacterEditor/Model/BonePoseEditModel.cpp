#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BonePoseEditModel.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Serialization/Compose/AssetComposer.h"

namespace sw::editor
{
    namespace
    {
        struct BonePoseEditModelInternal
        {

            static bool isSameRotation( const quaternion& lhs, const quaternion& rhs )
            {
                const bool bSameXY = MathUtil::abs( lhs._x - rhs._x ) <= MathUtil::kEpsilon && MathUtil::abs( lhs._y - rhs._y ) <= MathUtil::kEpsilon;
                const bool bSameZW = MathUtil::abs( lhs._z - rhs._z ) <= MathUtil::kEpsilon && MathUtil::abs( lhs._w - rhs._w ) <= MathUtil::kEpsilon;
                return bSameXY && bSameZW;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    BonePoseEditModel::BonePoseEditModel( CommandStack& stack, InteractionDelegate readInteraction )
        : _skeleton{}
        , _override{}
        , _state{ stack, _override.saveToString() }
    {
        _state.bindMeasured( SW_DELEGATE_LAMBDA( CaptureDelegate, [this]()
        { return _override; } ),
                             SW_DELEGATE_LAMBDA( ApplyDelegate, [this]( const ReferencePoseOverride& snapshot )
        {
            _override = snapshot;
            return true;
        } ),
                             SW_DELEGATE_LAMBDA( MeasureDelegate, []( const ReferencePoseOverride& snapshot )
        { return static_cast<uint64>( snapshot.saveToString().size() ); } ),
                             std::move( readInteraction ) );
    }

    bool BonePoseEditModel::loadSkeleton( const AssetID& assetID )
    {
        // 런타임과 같은 공유 캐시의 한 벌을 읽고 편집 문맥의 사본으로 받는다.
        const shared_ptr<const Skeleton> pLoaded = SharedAssetCache<Skeleton>::acquire( assetID.str() ).snapshot();
        if ( pLoaded == nullptr )
            return false;
        _skeleton = *pLoaded;
        return true;
    }

    void BonePoseEditModel::collectBoneNames( vector<hashed_string>& outListBoneName ) const
    {
        outListBoneName.clear();
        for ( uint32 index = 0; index < _skeleton.getBoneCount(); ++index )
        {
            outListBoneName.push_back( _skeleton.getBone( index )._name );
        }
    }

    void BonePoseEditModel::collectChildren( int32 parentIndex, vector<uint32>& outListChild ) const
    {
        outListChild.clear();
        for ( uint32 index = 0; index < _skeleton.getBoneCount(); ++index )
        {
            if ( _skeleton.getBone( index )._parentIndex == parentIndex )
                outListChild.push_back( index );
        }
    }

    bool BonePoseEditModel::tryGetEffectiveTransform( const hashed_string& bone, BoneTransform& outTransform ) const
    {
        const optional<uint32> boneIndex = _skeleton.findBoneIndex( bone );
        if ( boneIndex.has_value() == false )
            return false;
        outTransform                  = _skeleton.getBone( *boneIndex )._referencePose;
        const BoneOverride* pOverride = _override.findOverride( bone );
        if ( pOverride == nullptr )
            return true;
        if ( ( pOverride->_fieldMask & BoneOverride::kTranslationBit ) != 0 )
            outTransform._translation = pOverride->_translation;
        if ( ( pOverride->_fieldMask & BoneOverride::kRotationBit ) != 0 )
            outTransform._rotation = pOverride->_rotation;
        if ( ( pOverride->_fieldMask & BoneOverride::kScaleBit ) != 0 )
            outTransform._scale = pOverride->_scale;
        return true;
    }

    expected<BoneTransform> BonePoseEditModel::findCurrent( const hashed_string& bone ) const
    {
        BoneTransform current;
        if ( tryGetEffectiveTransform( bone, current ) )
            return current;
        return unexpected( Error{ ErrorKind::NotFound, "Bone is not in the skeleton", bone.view() } );
    }

    void BonePoseEditModel::commitOverride( string_view label, const BoneOverride& edit )
    {
        (void)_state.getEditRecorder().edit( label, [this, &edit]()
        {
            _override.setOverride( edit );
            return true;
        } );
    }

    expected<bool> BonePoseEditModel::setTranslation( const hashed_string& bone, const float3& translation )
    {
        const expected<BoneTransform> current = findCurrent( bone );
        if ( current.has_value() == false )
            return unexpected( current.error() );
        if ( current->_translation == translation )
            return false;
        BoneOverride edit;
        edit._bone        = bone;
        edit._translation = translation;
        edit._fieldMask   = BoneOverride::kTranslationBit;
        commitOverride( "Move Bone", edit );
        return true;
    }

    expected<bool> BonePoseEditModel::setRotationDegrees( const hashed_string& bone, const float3& degrees )
    {
        const expected<BoneTransform> current = findCurrent( bone );
        if ( current.has_value() == false )
            return unexpected( current.error() );
        const quaternion rotation = quaternion::makeFromYawPitchRoll( degrees * MathUtil::kDegreeToRadian );
        if ( BonePoseEditModelInternal::isSameRotation( current->_rotation, rotation ) )
            return false;
        BoneOverride edit;
        edit._bone      = bone;
        edit._rotation  = rotation;
        edit._fieldMask = BoneOverride::kRotationBit;
        commitOverride( "Rotate Bone", edit );
        return true;
    }

    expected<bool> BonePoseEditModel::setScale( const hashed_string& bone, const float3& scale )
    {
        const expected<BoneTransform> current = findCurrent( bone );
        if ( current.has_value() == false )
            return unexpected( current.error() );
        if ( current->_scale == scale )
            return false;
        BoneOverride edit;
        edit._bone      = bone;
        edit._scale     = scale;
        edit._fieldMask = BoneOverride::kScaleBit;
        commitOverride( "Scale Bone", edit );
        return true;
    }

    expected<void> BonePoseEditModel::clearBone( const hashed_string& bone )
    {
        if ( hasOverride( bone ) == false )
            return unexpected( Error{ ErrorKind::NotFound, "Bone has no override", bone.view() } );
        (void)_state.getEditRecorder().edit( "Reset Bone", [this, &bone]()
        {
            const bool bRemoved = _override.removeOverride( bone );
            SW_ASSERT( bRemoved );
            return bRemoved;
        } );
        return {};
    }

    expected<hashed_string> BonePoseEditModel::mirrorBone( const hashed_string& bone, const MirrorNameRules& rules )
    {
        string mirrorName;
        if ( rules.findMirrorName( bone.view(), mirrorName ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Bone has no left/right token", bone.view() } );
        const hashed_string counterpart{ string_view( mirrorName ) };
        if ( _skeleton.findBoneIndex( counterpart ).has_value() == false )
            return unexpected( Error{ ErrorKind::NotFound, "Mirror bone is not in the skeleton", counterpart.view() } );
        if ( hasOverride( bone ) == false )
            return unexpected( Error{ ErrorKind::NotFound, "Bone has no override to mirror", bone.view() } );
        (void)_state.getEditRecorder().edit( "Mirror Bone", [this, &bone, &counterpart]()
        {
            _override.addMirrorPair( bone, counterpart );
            const bool bMirrored = _override.mirrorOverride( bone );
            SW_ASSERT( bMirrored );
            (void)bMirrored;
            return true;
        } );
        return counterpart;
    }

    bool BonePoseEditModel::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        ReferencePoseOverride loaded;
        if ( loaded.loadFromDetachedText( xmlText, sourceName ) == false )
            return false;
        _override = std::move( loaded );
        _state.reset( _override.saveToString() );
        return true;
    }

    bool BonePoseEditModel::loadFromFile( const DiskPath& absolutePath )
    {
        string text;
        if ( FileUtil::readTextFile( absolutePath, text ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "BonePoseEditModel.ReferencePoseFileCould", "Reference pose file could not be read: %#", string( absolutePath.str() ).c_str() );
            return false;
        }
        return loadFromDetachedText( text, absolutePath.str() );
    }

    void BonePoseEditModel::clear()
    {
        _override = ReferencePoseOverride{};
        _state.reset( _override.saveToString() );
    }

    bool BonePoseEditModel::saveDocument( AssetWriter& writer, const DiskPath& path )
    {
        const string           text  = _override.saveToString();
        const AssetWriteResult saved = writer.save( path, [&text]( const AbsolutePath& writable )
        { return AssetComposer::saveText( writable, AssetSaveText::makeComplete( text ) ); } ); // 뼈마다 모든 칸을 쓴다
        if ( saved == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( saved == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "BonePoseEditModel.ReferencePoseFileCould2", "Reference pose file could not be written: %#", string( path.str() ).c_str() );
            return false;
        }
        _state.markSaved( text );
        return true;
    }
} // namespace sw::editor
