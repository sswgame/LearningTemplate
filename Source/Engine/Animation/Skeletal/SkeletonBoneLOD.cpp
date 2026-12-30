#include "pch.h"

#include "Engine/Animation/Skeletal/SkeletonBoneLOD.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 본 LOD 파일의 `<coreBones><bone name>` 한 줄입니다. */
    REFLECT()
    struct SkeletonBoneLODCoreBone
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
    };

    /** @brief 본 LOD 파일 루트입니다. */
    REFLECT()
    struct SkeletonBoneLODRootParams
    {
        REFLECT_BODY();

        PROPERTY( ItemElement = "bone", Name = "coreBones" )
        vector<SkeletonBoneLODCoreBone> _listCoreBone{};
        PROPERTY( ItemElement = "level", Name = "levels" )
        vector<SkeletonBoneLODLevel> _listLevel{};
    };

    namespace
    {
        struct SkeletonBoneLODInternal
        {
            /** @brief 남는 본의 부모 사슬을 남깁니다 — 자식이 뒤에 있으므로 뒤에서 앞으로 한 번 훑는다. */
            static void keepAncestors( const Skeleton& skeleton, vector<uint8>& inoutMask )
            {
                for ( uint32 boneIndex = skeleton.getBoneCount(); boneIndex-- > 0; )
                {
                    const int32 parentIndex = skeleton.getBone( boneIndex )._parentIndex;
                    if ( inoutMask[boneIndex] == SW_TRUE && parentIndex >= 0 )
                        inoutMask[static_cast<uint32>( parentIndex )] = SW_TRUE;
                }
            }

            static void markBone( const Skeleton& skeleton, const hashed_string& name, vector<uint8>& inoutMask )
            {
                // 부르는 쪽이 본 이름을 이미 검사했거나(핵심 본), 스켈레톤 자기 데이터(소켓 · 어태치먼트 — 읽기가 검사)다. 사용처 본은 없으면 지킬 것이 없다.
                const optional<uint32> boneIndex = skeleton.findBoneIndex( name );
                if ( boneIndex.has_value() )
                    inoutMask[*boneIndex] = SW_TRUE;
            }

            /** @brief 상속 규칙입니다(`coreBones` 는 `name` 열쇠 목록, `levels` 는 통째로 바뀐다). 팩 쿠커가 루트 이름으로 찾는다. */
            static DataInheritanceSchema makeInheritanceSchema()
            {
                DataInheritanceSchema schema{ "SkeletonBoneLOD" };
                schema._listChild.push_back( DataInheritanceSchema::makeKeyedList( "coreBones", "name" ) );
                return schema; // `levels` 는 규칙에 없어 자식이 적으면 통째로 바뀐다(단계 표는 한 벌로 맞춘다)
            }
        };
    } // namespace

    bool SkeletonBoneLOD::loadFromDetachedText( string_view xml, string_view sourceLabel, DataInheritanceSource& source )
    {
        // 변형은 부모 파일을 가리키고 차이만 적는다 — 펼친 한 벌을 읽는다(부모 없이 자식 칸만으로 읽지 않는다).
        if ( DataInheritance::findBasePath( xml ).empty() )
            return parseFlat( xml, sourceLabel );
        string flatText;
        if ( DataInheritance::flatten( xml, sourceLabel, SkeletonBoneLODInternal::makeInheritanceSchema(), source, flatText ) == false )
            return false;
        return parseFlat( flatText, sourceLabel );
    }

    bool SkeletonBoneLOD::parseFlat( string_view xml, string_view sourceLabel )
    {
        return StagedRead::into( *this, [&]( SkeletonBoneLOD& staged )
        {
            const bool bRead = DataDocumentUtil::loadDetachedDocument( xml, sourceLabel, "SkeletonBoneLOD", staged, &SkeletonBoneLOD::parseRoot );
            if ( bRead )
                staged._revision = IdentityToken::make(); // 번호 발급기 대신 정체성 토큰 — 마스크를 만든 쪽이 들고 비교한다
            return bRead;
        } );
    }

    bool SkeletonBoneLOD::loadFromAsset( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        string            text;
        if ( AssetIO::readTextAssetOrLog( assetID, "본 LOD", text ) == false )
            return false;
        // 에셋 id 로 합친다 — 부모 · 조건에 더해 덮어쓰기 층 · 다시 읽기 기록 · 접속 대조를 받는다(글 입구 `loadFromDetachedText` 는 id 가 없다).
        string flatText;
        bool   bComposed = false;
        if ( AssetComposer::compose( text, path, AssetComposeContext::forSchema( &SkeletonBoneLODInternal::makeInheritanceSchema ).withAsset( assetID ), flatText, bComposed ) == false )
            return false;
        return parseFlat( bComposed ? string_view{ flatText } : string_view{ text }, path );
    }

    bool SkeletonBoneLOD::parseRoot( const XMLNode& root, ValidationContext& context )
    {
        // 판정은 문맥에 적고 읽기를 멈추는 자리에서 낸다.
        auto [params, bRead] = XMLFields::readProperties<SkeletonBoneLODRootParams>( root, context );
        if ( bRead == false )
            return false;
        for ( const SkeletonBoneLODCoreBone& bone : params._listCoreBone )
        {
            _listCoreBone.push_back( bone._name );
        }
        for ( size_t levelIndex = 0; levelIndex < params._listLevel.size(); ++levelIndex )
        {
            const SkeletonBoneLODLevel& level = params._listLevel[levelIndex];
            if ( levelIndex > 0 && level._maxScreenSize >= params._listLevel[levelIndex - 1]._maxScreenSize )
            {
                context.addError( "SkeletonBoneLOD.BoneLODLevelMax", "level %# max_screen_size %# must be smaller than the previous level's", levelIndex, level._maxScreenSize );
                return false;
            }
            for ( const hashed_string& boneName : level._listRemovedBone )
            {
                // 같은 파일이 선언한 핵심 본을 빼면 읽기에서 멈춘다(부모 사슬 · 사용처의 본은 스켈레톤을 알아야 해서 `tryComputeMasks` 가 본다).
                if ( VectorUtil::contains( _listCoreBone, boneName ) == false )
                    continue;
                context.addError( "SkeletonBoneLOD.CoreBoneRemoved", "level %# removes core bone '%#'", levelIndex, boneName.c_str() );
                return false;
            }
        }
        _listLevel = std::move( params._listLevel );
        return context.hasError() == false; // 이름의 빈 철자(Xml.EmptyNameSpelled)도 읽기를 멈춘다
    }

    uint32 SkeletonBoneLOD::selectLevel( float32 screenSize ) const
    {
        uint32 level = 0;
        for ( uint32 levelIndex = 0; levelIndex < static_cast<uint32>( _listLevel.size() ); ++levelIndex )
        {
            if ( screenSize <= _listLevel[levelIndex]._maxScreenSize )
                level = levelIndex + 1;
        }
        return level;
    }

    bool SkeletonBoneLOD::tryComputeMasks( const Skeleton& skeleton, const vector<uint8>& requiredMask, vector<vector<uint8>>& outListMask, string_view sourceLabel ) const
    {
        outListMask.clear();
        const uint32  boneCount = skeleton.getBoneCount();
        vector<uint8> mask( boneCount, SW_TRUE );
        for ( const SkeletonBoneLODLevel& level : _listLevel )
        {
            for ( const hashed_string& boneName : level._listRemovedBone )
            {
                const optional<uint32> boneIndex = skeleton.findBoneIndex( boneName );
                if ( boneIndex.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "SkeletonBoneLOD.BoneLODBoneNot", "Bone LOD '%#': bone '%#' is not in the skeleton", sourceLabel, boneName.c_str() );
                    outListMask.clear();
                    return false;
                }
                mask[*boneIndex] = SW_FALSE;
            }
            // 부모가 앞에 있으므로 한 번 훑으면 뺀 본의 자손이 모두 빠진다.
            for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
            {
                const int32 parentIndex = skeleton.getBone( boneIndex )._parentIndex;
                if ( parentIndex >= 0 && mask[static_cast<uint32>( parentIndex )] == SW_FALSE )
                    mask[boneIndex] = SW_FALSE;
            }
            // 손 파일이 핵심 본(사용처가 가리키는 본 · 그 부모 사슬)을 빼면 조용히 넘기지 않는다 — 소켓 · IK 대상이 레퍼런스 포즈로 굳는다.
            for ( uint32 boneIndex = 0; boneIndex < boneCount && boneIndex < requiredMask.size(); ++boneIndex )
            {
                if ( requiredMask[boneIndex] == SW_TRUE && mask[boneIndex] == SW_FALSE )
                {
                    SW_LOG_ERROR_ID( "SkeletonBoneLOD.CoreBoneRemoved", "Bone LOD '%#': a level removes '%#', a core bone or the parent of one (sockets, rig, physics, notifies, <coreBones>) - the skeletalMesh keeps every bone",
                                     sourceLabel, skeleton.getBone( boneIndex )._name.c_str() );
                    outListMask.clear();
                    return false;
                }
            }
            outListMask.push_back( mask );
        }
        return true;
    }

    bool SkeletonBoneLOD::tryComputeRequiredMask( const Skeleton& skeleton, const SkeletonBoneLOD* pBoneLOD, const vector<hashed_string>& listUserBone, vector<uint8>& outRequiredMask, string_view sourceLabel )
    {
        using Internal = SkeletonBoneLODInternal;
        outRequiredMask.assign( skeleton.getBoneCount(), SW_FALSE );
        bool bValid = true;
        if ( pBoneLOD != nullptr )
        {
            for ( const hashed_string& name : pBoneLOD->_listCoreBone )
            {
                if ( skeleton.findBoneIndex( name ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "SkeletonBoneLOD.CoreBoneUnknown", "Bone LOD '%#': core bone '%#' is not in the skeleton", sourceLabel, name.c_str() );
                    bValid = false;
                    continue;
                }
                Internal::markBone( skeleton, name, outRequiredMask );
            }
        }
        // 스켈레톤 자체의 소켓(변형이 더한 자리)과 임포트 어태치먼트는 데이터에서 바로 나온다.
        for ( const SkeletonAttachment& attachment : skeleton.getAttachments() )
        {
            Internal::markBone( skeleton, attachment._parentBone, outRequiredMask );
        }
        for ( const SkeletonSocket& socket : skeleton.getSockets() )
        {
            Internal::markBone( skeleton, socket._parentBone, outRequiredMask );
        }
        for ( const hashed_string& name : listUserBone )
        {
            Internal::markBone( skeleton, name, outRequiredMask );
        }
        Internal::keepAncestors( skeleton, outRequiredMask );
        if ( bValid == false )
            outRequiredMask.clear();
        return bValid;
    }

    void SkeletonBoneLOD::computeMeshMasks( const Skeleton& skeleton, const Mesh& mesh, const vector<uint8>& requiredMask, vector<vector<uint8>>& outListMask )
    {
        outListMask.clear();
        const uint32 boneCount = skeleton.getBoneCount();
        for ( const MeshLOD& lod : mesh.getLODs() )
        {
            vector<uint8> mask = requiredMask;
            mask.resize( boneCount, SW_FALSE );
            for ( const uint16 joint : lod._listJoint ) // 메시가 단계를 받을 때 모아 둔 것이다 — 같은 메시를 입은 유닛마다 정점을 다시 훑지 않는다
            {
                if ( joint < boneCount )
                    mask[joint] = SW_TRUE;
            }
            SkeletonBoneLODInternal::keepAncestors( skeleton, mask );
            outListMask.push_back( std::move( mask ) );
        }
    }

    shared_ptr<const SkeletonBoneLODMaskSet> SkeletonBoneLODMaskCache::createMask( const Skeleton& skeleton, const SkeletonBoneLOD* pBoneLOD, const Mesh* pMesh,
                                                                                   const vector<hashed_string>& listUserBone, string_view sourceLabel )
    {
        shared_ptr<SkeletonBoneLODMaskSet> maskSet = make_shared<SkeletonBoneLODMaskSet>();
        // 핵심 본 선언이 스켈레톤에 없거나 손 파일이 핵심 본을 빼면 데이터 오류다 — 알리고 본 LOD 없이 간다(모든 본을 푼다).
        vector<uint8> requiredMask;
        if ( SkeletonBoneLOD::tryComputeRequiredMask( skeleton, pBoneLOD, listUserBone, requiredMask, sourceLabel ) == false )
            return maskSet;
        if ( pBoneLOD != nullptr && pBoneLOD->getLevelCount() > 0 )
        {
            if ( pBoneLOD->tryComputeMasks( skeleton, requiredMask, maskSet->_listMask, sourceLabel ) == false )
                maskSet->_listMask.clear();
        }
        else if ( pMesh != nullptr && pMesh->hasSkin() )
        {
            // 손 표가 없으면 그리는 메시의 LOD 에서 만든다 — 조립 캐릭터는 합친 메시라 부품 합집합이 기준이다.
            SkeletonBoneLOD::computeMeshMasks( skeleton, *pMesh, requiredMask, maskSet->_listMask );
            maskSet->_bAuto = SW_TRUE;
        }
        for ( const vector<uint8>& mask : maskSet->_listMask )
        {
            maskSet->_listBoneCount.push_back( static_cast<uint32>( ContainerUtil::countIf( mask, []( const uint8 bUsed )
            { return bUsed == SW_TRUE; } ) ) );
        }
        return maskSet;
    }

    shared_ptr<const SkeletonBoneLODMaskSet> SkeletonBoneLODMaskCache::getOrCreate( const Skeleton& skeleton, const SkeletonBoneLOD* pBoneLOD, const Mesh* pMesh,
                                                                                    const vector<hashed_string>& listUserBone, string_view sourceLabel )
    {
        const bool bReadsMesh = ( pBoneLOD == nullptr || pBoneLOD->getLevelCount() == 0 ) && pMesh != nullptr && pMesh->hasSkin();
        Entry      key{};
        key._skeletonID      = skeleton.getContentID();
        key._boneLODRevision = pBoneLOD != nullptr ? pBoneLOD->getRevision() : IdentityToken{};
        key._meshContentID   = bReadsMesh ? pMesh->getContentID() : IdentityToken{};
        {
            scoped_lock<mutex>                       lock{ _mutex };
            shared_ptr<const SkeletonBoneLODMaskSet> found = findLocked( key, listUserBone );
            if ( found != nullptr )
                return found;
        }
        // 잠금 밖에서 짓는다(오류 로그를 낸다). 같은 입력을 동시에 지은 워커가 있으면 먼저 넣은 벌을 쓴다.
        shared_ptr<const SkeletonBoneLODMaskSet> built = createMask( skeleton, pBoneLOD, pMesh, listUserBone, sourceLabel );
        scoped_lock<mutex>                       lock{ _mutex };
        shared_ptr<const SkeletonBoneLODMaskSet> found = findLocked( key, listUserBone );
        if ( found != nullptr )
            return found;
        VectorUtil::removeIf( _listEntry, []( const Entry& entry )
        { return entry._maskSet.expired(); } );
        key._listUserBone = listUserBone; // 넣을 때만 베낀다 — 적중(같은 차림의 유닛 대부분)은 할당이 없다
        key._maskSet      = built;
        _listEntry.push_back( std::move( key ) );
        return built;
    }

    shared_ptr<const SkeletonBoneLODMaskSet> SkeletonBoneLODMaskCache::findLocked( const Entry& key, const vector<hashed_string>& listUserBone ) const
    {
        for ( const Entry& entry : _listEntry )
        {
            const bool bSame = entry._skeletonID == key._skeletonID && entry._boneLODRevision == key._boneLODRevision && entry._meshContentID == key._meshContentID &&
                               entry._listUserBone == listUserBone;
            if ( bSame )
                return entry._maskSet.lock();
        }
        return nullptr;
    }

    string SkeletonBoneLOD::makePathForSkeleton( string_view skeletonPath )
    {
        return Skeleton::makeSidePath( skeletonPath, kExtension );
    }

    void SkeletonBoneLOD::makeSkeletonCandidatePaths( string_view boneLODPath, string& outImportedPath, string& outSiblingPath )
    {
        outImportedPath.clear();
        outSiblingPath.clear();
        if ( StringUtil::endsWith( boneLODPath, kExtension ) == false )
            return;
        const string_view                        stemPath = boneLODPath.substr( 0, boneLODPath.size() - kExtension.size() );
        const string_view                        stem     = PathUtil::getFileNamePart( stemPath );
        StringBuilder<constant::buffer::kMax256> importedPath;
        importedPath.appendFormat( "%#/%#%#", stemPath, stem, Skeleton::kExtension );
        outImportedPath.assign( importedPath.view() ); // 임포트한 스켈레톤은 옆 폴더에 있다(`Skeleton::makeSidePath` 의 거꾸로)
        StringBuilder<constant::buffer::kMax256> siblingPath;
        siblingPath.appendFormat( "%#%#", stemPath, Skeleton::kExtension );
        outSiblingPath.assign( siblingPath.view() );
    }

    SW_DATA_INHERITANCE_SCHEMA( SkeletonBoneLOD, &SkeletonBoneLODInternal::makeInheritanceSchema );

    SW_SHARED_ASSET_CACHE( SkeletonBoneLOD, SkeletonBoneLOD, SkeletonBoneLOD::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<SkeletonBoneLOD>( MemoryTag::Animation ) ) );

    // 스켈레톤 옆의 본 LOD(`SkeletalMeshComponent` 가 스켈레톤 경로에서 이 이름으로 찾는다) — 스켈레톤이 아니면 빈 글이다.
    SW_STATIC_REGISTRATION( AssetCompanionRule, SkeletonBoneLOD, "SkeletonBoneLOD", &SkeletonBoneLOD::makePathForSkeleton );
} // namespace sw

#include "SkeletonBoneLOD.cpp.gen.inl"
