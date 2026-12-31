#include "pch.h"

#include "Engine/Animation/Skeletal/Skeleton.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/Skeletal/SkeletonBoneLOD.h"
#include "Engine/Animation/Skeletal/SkeletonMirrorTable.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/System/Config/ConfigReader.h"

namespace sw
{
    SkeletonVariant::SkeletonVariant()
        : _bPartial{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SkeletonClipRule::SkeletonClipRule()
        : _bActive{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SkeletonVariantState::SkeletonVariantState() = default;

    SkeletonAttachment::SkeletonAttachment() = default;

    Skeleton::Skeleton()
        : _listParentIndex{}
        , _listReferenceModel{}
        , _listHierarchyHash{}
        , _listClipRule{}
        , _listBasePath{}
        , _boneLODPath{}
        , _mirrorTablePath{}
        , _listHeldSideAsset{}
        , _contentID{ IdentityToken::make() }
        , _firstAddedBone{ constant::InvalidIndex::kUint32 }
        , _translationRatio{ 1.0f }
        , _bPartial{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    expected<int32> Skeleton::addBone( const hashed_string& name, int32 parentIndex, const BoneTransform& referencePose )
    {
        // 부모가 자식보다 뒤에 있으면 모델 공간을 한 번 훑어서 구할 수 없다. 읽을 때 걸러 낸다.
        const int32 boneCount = static_cast<int32>( _listBone.size() );
        if ( parentIndex < constant::InvalidIndex::kInt32 || boneCount <= parentIndex )
            return unexpected( Error{ Error::Type::InvalidArgument, "the parent is not an already-added bone", name.c_str() } );
        // 이름이 본을 찾는 열쇠다(`findBoneIndex` 는 첫 일치). 겹치면 리그 · 클립 트랙 · 소켓이 뒤 본을 찾지 못한다(언리얼 FBX 임포트도 같은 이름 본을 거절한다).
        if ( findBoneIndex( name ).has_value() )
            return unexpected( Error{ Error::Type::InvalidArgument, "a bone with this name already exists", name.c_str() } );

        SkeletonBone bone{};
        bone._name          = name;
        bone._parentIndex   = parentIndex;
        bone._referencePose = referencePose;
        _listBone.push_back( bone );
        _listParentIndex.push_back( parentIndex );
        const float4x4 local = referencePose.toMatrix();
        _listReferenceModel.push_back( parentIndex < 0 ? local : local * _listReferenceModel[static_cast<uint32>( parentIndex )] );
        const string_view nameText = name.c_str();
        // 앞 본까지의 지문에 이어 접는다. 이름은 길이 없이 바이트로 접는다 — 값이 임포트한 메시(`MeshSkinBinding::_layoutHash`)에 남아 있어 바꾸면 다시 임포트해야 한다.
        Hasher hasher{ _listHierarchyHash.empty() ? Hash::kSeed64 : _listHierarchyHash.back() };
        hasher.add( reinterpret_cast<const uint8*>( nameText.data() ), nameText.size() ).add( parentIndex );
        _listHierarchyHash.push_back( hasher.finish() );
        _contentID = IdentityToken::make();
        return boneCount;
    }

    void Skeleton::computeReferenceInverseBinds( vector<float4x4>& outListInverseBind ) const
    {
        outListInverseBind = _listReferenceModel;
        for ( float4x4& model : outListInverseBind )
        {
            model = model.inverse();
        }
    }

    void Skeleton::rebuildReferenceModel()
    {
        Pose referencePose;
        referencePose.setToReference( *this );
        referencePose.computeModelSpace( _listParentIndex, _listReferenceModel );
    }

    uint64 Skeleton::getHierarchyHash( uint32 boneCount ) const
    {
        const bool bInRange = 0 < boneCount && boneCount <= _listHierarchyHash.size();
        return bInRange ? _listHierarchyHash[boneCount - 1] : 0u;
    }

    bool Skeleton::canDrawSkinBinding( const MeshSkinBinding& skinBinding ) const
    {
        const uint32 boneCount = skinBinding.getBoneCount();
        if ( boneCount == 0 || boneCount > getBoneCount() )
            return false;
        return skinBinding._layoutHash == MeshSkinBinding::kAnyLayout || skinBinding._layoutHash == getHierarchyHash( boneCount );
    }

    optional<uint32> Skeleton::findBoneIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&SkeletonBone::_name, uint32>( _listBone, name );
    }

    bool Skeleton::hasAncestor( uint32 boneIndex, uint32 ancestorIndex ) const
    {
        // 부모는 자식보다 앞에 있다(`addBone`) — 사슬은 끝난다.
        int32 current = _listParentIndex[boneIndex];
        while ( current >= 0 )
        {
            if ( static_cast<uint32>( current ) == ancestorIndex )
                return true;
            current = _listParentIndex[static_cast<uint32>( current )];
        }
        return false;
    }

    void Skeleton::clear()
    {
        _listBone.clear();
        _listParentIndex.clear();
        _listReferenceModel.clear();
        _listHierarchyHash.clear();
        _listAttachment.clear();
        _listSocket.clear();
        _listVariantState.clear();
        _listClipRule.clear();
        _listBasePath.clear();
        _boneLODPath.clear();
        _mirrorTablePath.clear();
        _listHeldSideAsset.clear();
        _firstAddedBone   = constant::InvalidIndex::kUint32;
        _translationRatio = 1.0f;
        _bPartial         = SW_FALSE;
        _contentID        = IdentityToken::make();
    }

    void Skeleton::setPartial( bool bPartial )
    {
        _bPartial  = bPartial ? SW_TRUE : SW_FALSE;
        _contentID = IdentityToken::make();
    }

    const SkeletonSocket* Skeleton::findSocket( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&SkeletonSocket::_name>( _listSocket, name );
    }

    BoneTransform Skeleton::applyClipRule( uint32 boneIndex, const BoneTransform& sampled ) const
    {
        if ( boneIndex >= _listClipRule.size() || _listClipRule[boneIndex]._bActive == SW_FALSE )
            return sampled;
        const SkeletonClipRule& rule   = _listClipRule[boneIndex];
        BoneTransform           result = sampled;
        switch ( rule._translationMode )
        {
            case RetargetTranslationMode::None:
                result._translation = rule._translation;
                break;
            case RetargetTranslationMode::ScaleByPelvisHeight:
                result._translation = rule._translation + ( sampled._translation - rule._sourceTranslation ) * _translationRatio;
                break;
            case RetargetTranslationMode::Copy:
                break;
        }
        result._rotation = ( rule._rotation * sampled._rotation ).normalized();
        result._scale    = float3::multiply( sampled._scale, rule._scale );
        return result;
    }

    bool Skeleton::addSocket( const SkeletonSocket& socket, string_view sourceLabel )
    {
        if ( findSocket( socket._name ) != nullptr )
        {
            SW_LOG_ERROR_ID( "Skeleton.SocketDuplicate", "Skeleton '%#': socket '%#' is defined twice", sourceLabel, socket._name.c_str() );
            return false;
        }
        if ( findBoneIndex( socket._parentBone ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "Skeleton.SocketNamesUnknownBone", "Skeleton '%#': socket '%#' names unknown bone '%#'", sourceLabel, socket._name.c_str(), socket._parentBone.c_str() );
            return false;
        }
        _listSocket.push_back( socket );
        _contentID = IdentityToken::make();
        return true;
    }

    bool Skeleton::addAttachment( const SkeletonAttachment& attachment, string_view sourceLabel )
    {
        if ( findBoneIndex( attachment._parentBone ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "Skeleton.SkeletonAttachmentNamesUnknown", "Skeleton '%#': attachment '%#' names unknown bone '%#'", sourceLabel, attachment._name.c_str(), attachment._parentBone.c_str() );
            return false;
        }
        _listAttachment.push_back( attachment );
        return true;
    }

    bool Skeleton::applyBoneOverride( const SkeletonBoneOverride& boneOverride, string_view sourceLabel )
    {
        const optional<uint32> boneIndex = findBoneIndex( boneOverride._bone );
        if ( boneIndex.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Skeleton.VariantOverrideUnknownBone", "Skeleton variant '%#': bone override names unknown bone '%#'", sourceLabel, boneOverride._bone.c_str() );
            return false;
        }
        _listClipRule.resize( _listBone.size() );
        SkeletonClipRule& rule = _listClipRule[*boneIndex];
        BoneTransform&    pose = _listBone[*boneIndex]._referencePose;
        // 변형의 변형이면 클립의 기준은 맨 위 스켈레톤 그대로이고 나머지 차이가 쌓인다.
        if ( rule._bActive == SW_FALSE )
            rule._sourceTranslation = pose._translation;
        pose._translation     = pose._translation * boneOverride._translationScale + boneOverride._translationOffset;
        pose._rotation        = ( boneOverride._rotation * pose._rotation ).normalized();
        pose._scale           = float3::multiply( pose._scale, boneOverride._scale );
        rule._translation     = pose._translation;
        rule._rotation        = ( boneOverride._rotation * rule._rotation ).normalized();
        rule._scale           = float3::multiply( rule._scale, boneOverride._scale );
        rule._translationMode = boneOverride._translationMode;
        rule._bActive         = SW_TRUE;
        _contentID            = IdentityToken::make();
        return true;
    }

    bool Skeleton::applyVariant( const SkeletonVariant& variant, const Skeleton& base, string_view sourceLabel )
    {
        *this = base;
        _listBasePath.insert( _listBasePath.begin(), variant._base.path() );
        _bPartial = ( base._bPartial == SW_TRUE || variant._bPartial == SW_TRUE ) ? SW_TRUE : SW_FALSE;

        bool bValid = true;
        for ( const SkeletonBoneOverride& boneOverride : variant._listBoneOverride )
        {
            bValid = applyBoneOverride( boneOverride, sourceLabel ) && bValid;
        }
        rebuildReferenceModel(); // 고친 본의 자손까지 모델 공간이 바뀐다 — 아래 `addBone` 이 이어 붙이기 전에 다시 쌓는다
        const bool bScalesByPelvis = ContainerUtil::containsIf( variant._listBoneOverride, []( const SkeletonBoneOverride& boneOverride )
        { return boneOverride._translationMode == RetargetTranslationMode::ScaleByPelvisHeight; } );
        if ( bValid && bScalesByPelvis )
        {
            // 골반 높이 비 — 리타깃(`PoseRetargeter`)과 같은 값이다. 변형의 변형은 부모의 비에 곱해 맨 위 기준을 지킨다.
            const optional<uint32>  pelvisBone    = findBoneIndex( variant._pelvisBone );
            const vector<float4x4>& listBaseModel = base.getReferenceModel();
            const vector<float4x4>& listModel     = getReferenceModel();
            const bool              bPelvisValid  = pelvisBone.has_value() && MathUtil::abs( listBaseModel[*pelvisBone].getTranslation()._y ) > MathUtil::kEpsilon;
            if ( bPelvisValid == false )
            {
                SW_LOG_ERROR_ID( "Skeleton.VariantPelvisInvalid", "Skeleton variant '%#': ScaleByPelvisHeight needs _pelvisBone, a bone above the origin in the base (got '%#')", sourceLabel, variant._pelvisBone.c_str() );
                bValid = false;
            }
            else
            {
                _translationRatio = base._translationRatio * listModel[*pelvisBone].getTranslation()._y / listBaseModel[*pelvisBone].getTranslation()._y;
            }
        }
        for ( const SkeletonAddedBone& added : variant._listAddedBone )
        {
            const optional<uint32> parentBone = findBoneIndex( added._parentBone );
            if ( findBoneIndex( added._name ).has_value() || parentBone.has_value() == false )
            {
                SW_LOG_ERROR_ID( "Skeleton.VariantAddedBoneInvalid", "Skeleton variant '%#': added bone '%#' already exists or its parent '%#' does not", sourceLabel, added._name.c_str(), added._parentBone.c_str() );
                bValid = false;
                continue;
            }
            _firstAddedBone = MathUtil::min( _firstAddedBone, getBoneCount() );
            (void)addBone( added._name, static_cast<int32>( *parentBone ), added._referencePose ); // 부모가 있는 번호다
        }
        // 합친 뒤의 검증이다 — 부모의 메시 · 클립은 본 번호로 잇는다(`getHierarchyHash`). 차이 칸이 번호를 바꾸는 꼴을 더하면 여기서 멈춘다.
        const uint32 baseBoneCount = base.getBoneCount();
        if ( getHierarchyHash( baseBoneCount ) != base.getHierarchyHash( baseBoneCount ) )
        {
            SW_LOG_ERROR_ID( "Skeleton.VariantMovedBaseBones", "Skeleton variant '%#': the base bones must keep their numbers and parents", sourceLabel );
            bValid = false;
        }
        // 더한 본은 규칙이 없다 — 클립에 없는 본이고 있어도 그대로 재생한다.
        if ( _listClipRule.empty() == false )
            _listClipRule.resize( _listBone.size() );
        for ( const SkeletonSocket& socket : variant._listSocket )
        {
            bValid = addSocket( socket, sourceLabel ) && bValid;
        }
        for ( const SkeletonAttachment& attachment : variant._listAttachment )
        {
            bValid = addAttachment( attachment, sourceLabel ) && bValid;
        }
        _contentID = IdentityToken::make(); // 고친 칸이 없어도 부모와 다른 스켈레톤이다(부모 경로 · 부품 여부)
        if ( bValid == false )
            clear();
        return bValid;
    }

    bool Skeleton::loadFromDetachedText( string_view xml, string_view sourceLabel )
    {
        return loadComposed( xml, sourceLabel, AssetComposer::forMerge( &Skeleton::mergeVariantText ) );
    }

    bool Skeleton::loadComposed( string_view xml, string_view sourceLabel, const AssetComposer& context )
    {
        // `parseFlat` 은 칸을 지운 읽기에 자기를 넘기므로 새 스켈레톤에만 부른다(지면 지금 스켈레톤이 그대로다).
        return StagedRead::into( *this, [&]( Skeleton& staged )
        {
            string flatText;
            bool   bComposed = false;
            if ( context.compose( xml, sourceLabel, flatText, bComposed ) == false )
                return false;
            return staged.parseFlat( bComposed ? string_view( flatText ) : xml, sourceLabel );
        } );
    }

    bool Skeleton::mergeVariantText( string_view text, string_view sourceName, DataInheritanceSource& source, string& outText )
    {
        // 사슬의 순환 · 깊이 · 없는 부모는 공통 `_base` 의 규칙이다. 층의 차이는 덮어쓰기가 아니라 쌓임(뼈 비율 곱 · 클립 규칙)이라 칸으로 합치지 않고 위 층부터 차례로 얹는다.
        vector<DataInheritance::Layer> listLayer;
        Skeleton                       skeleton;
        if ( DataInheritance::collectChain( text, sourceName, source, listLayer ) == false || skeleton.parseFlat( listLayer.front()._text, listLayer.front()._id ) == false )
            return false;
        for ( size_t index = 1; index < listLayer.size(); ++index )
        {
            const DataInheritance::Layer& layer = listLayer[index];
            SkeletonVariant               variant;
            Skeleton                      merged;
            if ( ConfigReader::readConfigXMLDocument( &variant, *SkeletonVariant::StaticType(), layer._text, layer._id.c_str() ) == false || merged.applyVariant( variant, skeleton, layer._id ) == false )
                return false;
            skeleton = std::move( merged );
        }
        SkeletonVariantState state;
        state._listClipRule     = skeleton._listClipRule;
        state._listBasePath     = skeleton._listBasePath;
        state._firstAddedBone   = skeleton._firstAddedBone;
        state._translationRatio = skeleton._translationRatio;
        skeleton._listVariantState.push_back( std::move( state ) );
        outText = skeleton.toXML();
        return true;
    }

    bool Skeleton::parseFlat( string_view xml, string_view sourceLabel )
    {
        // 키는 대소문자까지 맞아야 하고, 모르는 속성 · 자식 · 빠진 칸 · 읽지 못한 값은 오류다(`readConfigXMLDocument` 가 로그로 알린다).
        const string label{ sourceLabel };
        return ConfigReader::readConfigXMLDocument( this, *StaticType(), xml, label.c_str() ) && rebuildFromLoaded( sourceLabel );
    }

    bool Skeleton::loadCopyFromAsset( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        string            text;
        if ( AssetIO::readTextAssetOrLog( assetID, "스켈레톤", text ) == false )
            return false;
        return loadComposed( text, path, AssetComposer::forMerge( &Skeleton::mergeVariantText ).withAsset( assetID ) );
    }

    bool Skeleton::loadFromAsset( const AssetID& assetID )
    {
        if ( loadCopyFromAsset( assetID ) == false )
            return false;
        // 곁 파일은 이름 규칙으로 찾아 참조를 따라가는 미리 읽기가 모른다. 못 읽으면 그 종류의 로더가 오류를 남기고 스켈레톤은 남는다.
        _boneLODPath = findSidePath( assetID.view(), &SkeletonBoneLOD::makePathForSkeleton );
        if ( _boneLODPath.empty() == false )
            _listHeldSideAsset.push_back( SharedAssetCache<SkeletonBoneLOD>::load( _boneLODPath ).snapshot() );
        _mirrorTablePath = findSidePath( assetID.view(), &SkeletonMirrorTable::makePathForSkeleton );
        if ( _mirrorTablePath.empty() == false )
            _listHeldSideAsset.push_back( SharedAssetCache<SkeletonMirrorTable>::load( _mirrorTablePath ).snapshot() );
        return true;
    }

    bool Skeleton::rebuildFromLoaded( string_view sourceLabel )
    {
        if ( _listBone.empty() )
        {
            SW_LOG_ERROR_ID( "Skeleton.SkeletonListBoneMustNot", "Skeleton '%#': _listBone must not be empty", sourceLabel );
            return false;
        }
        // 부모가 자식보다 뒤에 있으면 모델 공간을 한 번 훑어서 구할 수 없다. `addBone` 이 거르므로 그 길로 다시 쌓는다.
        const vector<SkeletonBone>         listLoadedBone       = std::move( _listBone );
        const vector<SkeletonAttachment>   listLoadedAttachment = std::move( _listAttachment );
        const vector<SkeletonSocket>       listLoadedSocket     = std::move( _listSocket );
        const vector<SkeletonVariantState> listLoadedState      = std::move( _listVariantState );
        const uint8                        bPartial             = _bPartial;
        clear();
        _bPartial = bPartial;
        for ( const SkeletonBone& bone : listLoadedBone )
        {
            const expected<int32> added = addBone( bone._name, bone._parentIndex, bone._referencePose );
            if ( added.has_value() == false )
            {
                SW_LOG_ERROR_ID( "Skeleton.SkeletonBoneRejected", "Skeleton '%#': %# (a bone names an earlier bone as its parent and a name no other bone has)", sourceLabel, added.error() );
                return false;
            }
        }
        for ( const SkeletonAttachment& attachment : listLoadedAttachment )
        {
            if ( addAttachment( attachment, sourceLabel ) == false )
                return false;
        }
        for ( const SkeletonSocket& socket : listLoadedSocket )
        {
            if ( addSocket( socket, sourceLabel ) == false )
                return false;
        }
        if ( listLoadedState.empty() )
            return true;
        const SkeletonVariantState& state       = listLoadedState.front();
        const bool                  bStateValid = listLoadedState.size() == 1 && ( state._listClipRule.empty() || state._listClipRule.size() == _listBone.size() );
        if ( bStateValid == false )
        {
            SW_LOG_ERROR_ID( "Skeleton.VariantStateInvalid", "Skeleton '%#': _listVariantState must be one entry with a clip rule per bone", sourceLabel );
            return false;
        }
        _listClipRule     = state._listClipRule;
        _listBasePath     = state._listBasePath;
        _firstAddedBone   = state._firstAddedBone;
        _translationRatio = state._translationRatio;
        return true;
    }

    string Skeleton::makeSidePath( string_view skeletonPath, string_view extension )
    {
        if ( StringUtil::endsWith( skeletonPath, kExtension ) == false )
            return string{};
        const string_view stemPath = skeletonPath.substr( 0, skeletonPath.size() - kExtension.size() );
        string_view       folder;
        string_view       stem;
        PathUtil::splitPath( stemPath, folder, stem );
        if ( folder.empty() == false )
            folder.remove_suffix( 1 ); // 끝 구분자
        const string_view folderName = PathUtil::getFileNamePart( folder );
        // 임포트 옆 폴더(폴더 이름 = 파일 이름)는 다시 임포트할 때 지워진다. 그 밖의 메시 옆에 둔다.
        string path = ( folder.empty() == false && folderName == stem ) ? string{ folder } : string{ stemPath };
        path.append( extension.data(), extension.size() );
        return path;
    }

    string Skeleton::findSidePath( string_view skeletonPath, string ( *pfnMakePath )( string_view ) ) const
    {
        // 변형은 곁에 없으면 부모의 것을 쓴다(본 이름으로 찾으므로 그대로 맞는다).
        string path = pfnMakePath( skeletonPath );
        for ( const string& basePath : _listBasePath )
        {
            if ( path.empty() == false && AssetIO::hasAsset( AssetID{ path } ) )
                break;
            path = pfnMakePath( basePath );
        }
        if ( path.empty() || AssetIO::hasAsset( AssetID{ path } ) == false )
            return string{};
        return path;
    }

    string Skeleton::toXML() const
    {
        return XMLSerializer::serialize( this, *StaticType(), SerializeWriteParams().withoutDefaults() );
    }

    SW_DATA_INHERITANCE_SCHEMA( SkeletonVariant, &Skeleton::mergeVariantText );

    SW_SHARED_ASSET_CACHE( Skeleton, Skeleton, Skeleton::kAssetType.withLoader( AssetTypeLoader::of<Skeleton>( MemoryTag::Animation ) ) );
} // namespace sw
