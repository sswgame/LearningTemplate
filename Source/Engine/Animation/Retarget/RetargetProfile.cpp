#include "pch.h"

#include "Engine/Animation/Retarget/RetargetProfile.h"

#include "Core/Base/ReadResult.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 파일 루트(`<RetargetProfile …>`)입니다. 적지 않은 루트 · 골반 짝은 아직 고르지 않은 쌍이다(새 문서). */
    REFLECT()
    struct RetargetProfileRootParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "source_skeleton" )
        AssetRef<Skeleton> _sourceSkeleton; // `{}` 를 붙이면 앞선 선언만 아는 헤더에서 AssetRef<T> 생성자가 인스턴스화된다
        PROPERTY( Name = "target_skeleton" )
        AssetRef<Skeleton> _targetSkeleton;
        PROPERTY( Name = "translation" )
        RetargetTranslationMode _translation{ RetargetTranslationMode::ScaleByPelvisHeight };
        PROPERTY( Name = "map_same_names" )
        uint8 _bMapSameNames : 1;
        PROPERTY( Name = "height_ratio", Min = 0.0001, Units = ratio ) ///< 적지 않으면 0(골반 높이 비를 계산한다) — 적으면 양수여야 한다
        float32 _heightRatio{ 0.0f };
        PROPERTY( Name = "root" )
        optional<RetargetBonePair> _root{};
        PROPERTY( Name = "pelvis" )
        optional<RetargetBonePair> _pelvis{};
        PROPERTY( Required, Name = "chains" )
        vector<RetargetChain> _listChain{};
        PROPERTY( Name = "bone_map" )
        vector<RetargetBonePair> _listBonePair{};
        PROPERTY( Name = "target_pose" )
        vector<RetargetPoseBone> _listTargetPose{};

        RetargetProfileRootParams(); // `Skeleton` 이 완전한 .cpp 에서 짓는다
    };

    namespace
    {
        /**
         * @brief 상속 규칙입니다. `root` · `pelvis` 는 구조체 칸, 사슬은 이름, 뼈 짝은 원본 뼈, 자세는 뼈가 열쇠입니다.
         * @details 사슬의 뼈 목록은 열쇠가 없어 통째로 바뀐다(순서가 뜻이다). 같은 원본에 대상 뼈 이름만 다른 스켈레톤의 프로필이 차이 파일 하나다.
         */
        DataInheritanceSchema makeRetargetInheritanceSchema()
        {
            DataInheritanceSchema schema{ "RetargetProfile" };
            schema._listChild.emplace_back( "root" );
            schema._listChild.emplace_back( "pelvis" );
            schema._listChild.push_back( DataInheritanceSchema::makeKeyedList( "chains", "name" ) );
            schema._listChild.push_back( DataInheritanceSchema::makeKeyedList( "bone_map", "source" ) );
            schema._listChild.push_back( DataInheritanceSchema::makeKeyedList( "target_pose", "bone" ) );
            return schema;
        }
        SW_DATA_INHERITANCE_SCHEMA( RetargetProfile, &makeRetargetInheritanceSchema ); // 팩 쿠커가 루트 이름으로 찾는다
    } // namespace

    RetargetProfileRootParams::RetargetProfileRootParams()
        : _bMapSameNames{ SW_FALSE }
    {
    }

    RetargetProfile::RetargetProfile()
        : _listChain{}
        , _listBonePair{}
        , _listTargetPose{}
        , _sourceSkeletonPath{}
        , _targetSkeletonPath{}
        , _baseID{}
        , _sourceRoot{}
        , _targetRoot{}
        , _sourcePelvis{}
        , _targetPelvis{}
        , _heightRatioOverride{ 0.0f }
        , _translationMode{ RetargetTranslationMode::ScaleByPelvisHeight }
        , _bMapSameNames{ SW_FALSE }
    {
    }

    void RetargetProfile::setRootAndPelvis( const hashed_string& sourceRoot, const hashed_string& targetRoot, const hashed_string& sourcePelvis,
                                            const hashed_string& targetPelvis, RetargetTranslationMode mode )
    {
        _sourceRoot      = sourceRoot;
        _targetRoot      = targetRoot;
        _sourcePelvis    = sourcePelvis;
        _targetPelvis    = targetPelvis;
        _translationMode = mode;
    }

    bool RetargetProfile::loadFromDetachedText( string_view xml, string_view sourceLabel )
    {
        return loadComposed( xml, sourceLabel, AssetComposer::forSchema( &makeRetargetInheritanceSchema ) );
    }

    bool RetargetProfile::restoreFromSnapshotText( string_view xml, string_view sourceLabel )
    {
        return StagedRead::into( *this, [&]( RetargetProfile& staged )
        {
            return DataDocumentUtil::loadDetachedDocument( xml, sourceLabel, "RetargetProfile", [&staged]( const XMLDocument&, const XMLNode& root, ValidationContext& )
            {
                ValidationContext ignored; // 칸 오류는 편집 중이라는 뜻이고 읽은 값은 남는다 — 알리는 것은 저장 앞의 검사다
                staged.applyRootParams( std::move( XMLFields::readProperties<RetargetProfileRootParams>( root, ignored )._value ) );
                return true;
            } );
        } );
    }

    bool RetargetProfile::loadComposed( string_view xml, string_view sourceLabel, const AssetComposer& context )
    {
        return StagedRead::into( *this, [&]( RetargetProfile& staged )
        {
            string flatText;
            bool   bComposed = false; // 펼치지 않으면 flatText 는 빈 채로 남는다
            if ( context.compose( xml, sourceLabel, flatText, bComposed ) == false )
                return false;
            const bool bParsed =
                DataDocumentUtil::loadDetachedDocument( flatText.empty() ? xml : string_view{ flatText }, sourceLabel, "RetargetProfile", staged, &RetargetProfile::parseRoot );
            if ( bParsed )
                staged._baseID = DataInheritance::findBasePath( xml ); // 저장이 부모와의 차이로 쓰려고 든다(읽은 값은 펼친 한 벌이다)
            return bParsed;
        } );
    }

    bool RetargetProfile::saveToFile( const AbsolutePath& absPath ) const
    {
        const string fullText = toXML();
        if ( _baseID.empty() == false )
        {
            RetargetProfile parent;
            if ( parent.loadFromAsset( AssetID{ _baseID } ) == false )
            {
                DataInheritance::reportBaseNotFound( _baseID, absPath.str() );
                return false;
            }
            return AssetSaveUtil::saveDelta( absPath, fullText, parent.toXML(), makeRetargetInheritanceSchema(), _baseID, [&absPath]( const string& deltaText )
            {
                RetargetProfile reread;
                return reread.loadFromDetachedText( deltaText, absPath.str() ) ? reread.toXML() : string{};
            } );
        }
        if ( AssetSaveUtil::saveText( absPath, AssetSaveUtil::SaveText::makeWithComplete( fullText, fullText ) ) == false ) // 차이면 펼친 글이 짝이다
        {
            SW_LOG_ERROR_ID( "RetargetProfile.WriteFailed", "Retarget profile could not be written: %#", absPath.str() );
            return false;
        }
        return true;
    }

    bool RetargetProfile::loadFromAsset( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        string            text;
        if ( AssetIO::readTextAssetOrLog( assetID, "리타깃 프로필", text ) == false )
            return false;
        return loadComposed( text, path, AssetComposer::forSchema( &makeRetargetInheritanceSchema ).withAsset( assetID ) );
    }

    string RetargetProfile::toXML() const
    {
        RetargetProfileRootParams rootParams;
        rootParams._sourceSkeleton = _sourceSkeletonPath;
        rootParams._targetSkeleton = _targetSkeletonPath;
        rootParams._translation    = _translationMode;
        rootParams._bMapSameNames  = _bMapSameNames == SW_TRUE;
        rootParams._heightRatio    = _heightRatioOverride;
        rootParams._listChain      = _listChain;
        rootParams._listBonePair   = _listBonePair;
        rootParams._listTargetPose = _listTargetPose;
        // 아직 고르지 않은 쌍(새 문서)은 적지 않는다 — 적으면 빈 이름이 필수 칸 검사에 걸려 글이 다시 읽히지 않는다. 쓰는 쪽(`PoseRetargeter`)이 없는 뼈를 오류로 낸다.
        if ( _sourceRoot.empty() == false || _targetRoot.empty() == false )
            rootParams._root = RetargetBonePair{ _sourceRoot, _targetRoot };
        if ( _sourcePelvis.empty() == false || _targetPelvis.empty() == false )
            rootParams._pelvis = RetargetBonePair{ _sourcePelvis, _targetPelvis };
        XMLDocument document;
        XMLFields::writeProperties( document.appendRoot( "RetargetProfile" ), rootParams ); // 기본값과 같은 칸은 적지 않는다
        return document.saveToString();
    }

    void RetargetProfile::setSkeletonPaths( string_view sourcePath, string_view targetPath )
    {
        _sourceSkeletonPath = string{ sourcePath };
        _targetSkeletonPath = string{ targetPath };
    }

    bool RetargetProfile::parseRoot( const XMLNode& root, ValidationContext& issues )
    {
        auto [rootParams, bRead] = XMLFields::readProperties<RetargetProfileRootParams>( root, issues );
        if ( bRead == false )
            return false;

        unordered_set<hashed_string> uniquePoseBone; // 뼈 수만큼 늘 수 있어 목록을 다시 훑지 않고 집합으로 겹침을 본다
        for ( const RetargetPoseBone& poseBone : rootParams._listTargetPose )
        {
            if ( uniquePoseBone.insert( poseBone._bone ).second )
                continue;
            issues.addError( "RetargetProfile.RetargetProfileDuplicateTarget", "duplicate target pose bone '%#'", poseBone._bone.c_str() );
            return false;
        }
        unordered_set<hashed_string> uniqueChain;
        for ( const RetargetChain& chain : rootParams._listChain )
        {
            if ( uniqueChain.insert( chain._name ).second )
                continue;
            issues.addError( "RetargetProfile.RetargetProfileDuplicateChain", "duplicate chain '%#'", chain._name.c_str() );
            return false;
        }
        applyRootParams( std::move( rootParams ) );
        return true;
    }

    void RetargetProfile::applyRootParams( RetargetProfileRootParams&& rootParams )
    {
        _sourceSkeletonPath  = rootParams._sourceSkeleton.path();
        _targetSkeletonPath  = rootParams._targetSkeleton.path();
        _translationMode     = rootParams._translation;
        _bMapSameNames       = rootParams._bMapSameNames ? SW_TRUE : SW_FALSE;
        _heightRatioOverride = rootParams._heightRatio;
        if ( rootParams._root.has_value() )
        {
            _sourceRoot = rootParams._root->_source;
            _targetRoot = rootParams._root->_target;
        }
        if ( rootParams._pelvis.has_value() )
        {
            _sourcePelvis = rootParams._pelvis->_source;
            _targetPelvis = rootParams._pelvis->_target;
        }
        _listChain      = std::move( rootParams._listChain );
        _listBonePair   = std::move( rootParams._listBonePair );
        _listTargetPose = std::move( rootParams._listTargetPose );
    }

    SW_SHARED_ASSET_CACHE( RetargetProfile, RetargetProfile, RetargetProfile::kAssetType.withLoader( AssetTypeLoader::of<RetargetProfile>( MemoryTag::Animation ) ) );
} // namespace sw

#include "RetargetProfile.cpp.gen.inl"
