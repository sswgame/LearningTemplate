#include "pch.h"

#include "Engine/Animation/AnimationSet.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Retarget/RetargetProfile.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetLoadOperation.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Config/EngineConfig.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @brief 셋의 클립 한 줄(`<clip name path/>` · `<clip name set [source] [retarget]/>`)입니다. 경로와 셋 중 하나만 적는다.
     * @details `path` 는 클립 파일이고 임포트한 셋이 쓴다(저장 글은 `AssetRefBase::toText`). 손으로 쓰는 셋은 임포트한 클립을 `set`(그 셋의 같은 이름, 또는 `source` 이름)으로 가리킨다 — 클립의 자리를 두 번 적지 않는다.
     *          바탕의 `path` 줄을 `set` 으로 바꾸는 차이는 `_op="Replace"` 를 적는다(칸을 합치면 둘 다 남아 오류다).
     */
    REFLECT()
    struct AnimationSetClipParams
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        string _name{};
        PROPERTY()
        AssetRef<AnimationClip> _path; // `{}` 를 붙이면 앞선 선언만 아는 헤더에서 AssetRef<T> 생성자가 인스턴스화된다
        PROPERTY()
        AssetRef<AnimationSet> _set;
        PROPERTY()
        string _source{};
        PROPERTY()
        AssetRef<RetargetProfile> _retarget; ///< 다른 뼈대의 클립이면 그 리타깃 프로필(`.retarget.xml`). 가져오기(`--import-models`)가 구운 클립(`AnimationSet::makeRetargetedClipPath`)을 쓴다 — 언리얼 리타깃 배치처럼 구운 결과는 가져오기 산출물이다

        AnimationSetClipParams(); // `AnimationClip` · `RetargetProfile` 이 완전한 .cpp 에서 짓는다
    };

    /** @brief 셋 파일 루트(`<AnimationSet>`)입니다. 이름 겹침 · 사슬은 `AnimationSet` 이 읽은 줄로 본다. */
    REFLECT()
    struct AnimationSetRootParams
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "clip" )
        vector<AnimationSetClipParams> _listClip{};
    };

    namespace
    {
        /** @brief 셋 XML 의 원소 이름입니다. */
        struct AnimationSetInternal
        {
            static constexpr const utf8* kRootName = "AnimationSet";

            /** @brief 상속 규칙입니다. 루트의 자식이 곧 이름을 열쇠로 하는 목록입니다. */
            static DataInheritanceSchema makeInheritanceSchema()
            {
                DataInheritanceSchema schema{ kRootName };
                schema._keyAttribute = "name";
                schema._listKeptAttribute.emplace_back( AssetXMLFormat::kXMLAttributeName );
                return schema;
            }

            /** @brief 원본 클립을 프로필로 구운 클립의 자원 경로입니다(`EngineConfig::_retargetedClipFolder/<프로필 이름>/<원본 클립 파일 이름>`). 가져오기가 쓰고 셋이 읽는다 — 두 쪽이 이 하나로 맞춘다. */
            static string makeRetargetedClipPath( string_view profilePath, string_view sourceClipPath )
            {
                string profileName{ PathUtil::getFileNamePart( profilePath ) };
                profileName = profileName.substr( 0, profileName.find( '.' ) ); // `knight_to_minion.retarget.xml` → `knight_to_minion`
                return PathUtil::joinPath( PathUtil::joinPath( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._retargetedClipFolder.get(), profileName ), PathUtil::getFileNamePart( sourceClipPath ) );
            }
        };
        SW_DATA_INHERITANCE_SCHEMA( AnimationSet, &AnimationSetInternal::makeInheritanceSchema ); // 팩 쿠커가 루트 이름으로 찾는다
    } // namespace

    struct AnimationSet::ChainLoad
    {
        unordered_map<string, AnimationSet> _mapLoaded;   ///< 다 읽은 셋(경로 → 표). 줄마다 다시 읽으면 줄 수 k 에 깊이 d 면 k^d 번 읽는다
        vector<string>                      _listLoading; ///< 읽는 중인 경로. 여기 있는 경로를 다시 열면 순환이다
    };

    AnimationSetClipParams::AnimationSetClipParams() = default;

    const string* AnimationSet::findClipPath( const hashed_string& name ) const
    {
        const string lowered = StringUtil::toLower( name.c_str() );
        const auto   it      = _uniqueEntry.find( string_view{ lowered } );
        return it != _uniqueEntry.end() ? &it->_clipPath : nullptr;
    }

    void AnimationSet::insertEntry( Entry entry )
    {
        // 집합의 원소는 고치지 못하므로 같은 이름의 줄을 빼고 새 줄을 넣는다.
        const auto it = _uniqueEntry.find( string_view{ entry._name } );
        if ( it != _uniqueEntry.end() )
            _uniqueEntry.erase( it );
        (void)_uniqueEntry.insert( std::move( entry ) );
    }

    void AnimationSet::setClip( string_view name, string_view clipPath )
    {
        insertEntry( Entry{ StringUtil::toLower( name ), string( clipPath ) } );
    }

    string AnimationSet::saveToString() const
    {
        XMLDocument   document;
        const XMLNode root = document.appendRoot( AnimationSetInternal::kRootName );
        AssetXMLFormat::writeXMLVersion( root, kAssetType._formatVersion );
        AnimationSetRootParams params;
        params._listClip.reserve( _uniqueEntry.size() );
        for ( const Entry& entry : _uniqueEntry )
        {
            AnimationSetClipParams& clip = params._listClip.emplace_back();
            clip._name                   = entry._name;
            clip._path                   = entry._clipPath;
        }
        XMLFields::writeProperties( root, params );
        return document.saveToString();
    }

    bool AnimationSet::loadFromDetachedText( string_view xml, string_view sourceLabel )
    {
        const AssetComposer context = AssetComposer::forSchema( &AnimationSetInternal::makeInheritanceSchema );
        ChainLoad           chain;
        return StagedRead::into( *this, [&]( AnimationSet& staged )
        { return staged.parseChained( xml, sourceLabel, 0, context, chain ); } );
    }

    bool AnimationSet::loadCopyFromAsset( const AssetID& assetID )
    {
        string text;
        if ( AssetIO::readTextAssetOrLog( assetID, "애니메이션 세트", text ) == false )
            return false;
        const AssetComposer context = AssetComposer::forSchema( &AnimationSetInternal::makeInheritanceSchema ).withAsset( assetID );
        ChainLoad           chain;
        chain._listLoading.emplace_back( assetID.view() );
        return StagedRead::into( *this, [&]( AnimationSet& staged )
        { return staged.parseChained( text, assetID.view(), 0, context, chain ); } );
    }

    bool AnimationSet::loadFromAsset( const AssetID& assetID )
    {
        if ( loadCopyFromAsset( assetID ) == false )
            return false;
        // 먼저 모두 걸어 워커들이 나란히 읽게 한다. 아직 아무도 집지 않은 로드는 `wait` 가 이 스레드에서 읽으므로 워커 안에서 기다려도 멈추지 않는다.
        vector<SharedAssetHandle<AnimationClip>> listLoad;
        listLoad.reserve( _uniqueEntry.size() );
        for ( const Entry& entry : _uniqueEntry )
        {
            listLoad.push_back( SharedAssetCache<AnimationClip>::request( entry._clipPath ) );
        }
        _listHeldClip.reserve( listLoad.size() );
        for ( const SharedAssetHandle<AnimationClip>& load : listLoad )
        {
            _listHeldClip.push_back( load.wait() );
        }
        return true;
    }

    const AnimationSet* AnimationSet::loadChained( string_view path, uint32 depth, ChainLoad& chain )
    {
        const string key{ path };
        const auto   itLoaded = chain._mapLoaded.find( key );
        if ( itLoaded != chain._mapLoaded.end() )
            return &itLoaded->second;
        if ( VectorUtil::contains( chain._listLoading, key ) )
        {
            SW_LOG_ERROR_ID( "AnimationSet.ChainLoop", "Animation set 'set' chain comes back to '%#' - the set is not loaded", path );
            return nullptr;
        }
        if ( depth >= kChainLimits._maxDepth )
        {
            SW_LOG_ERROR_ID( "AnimationSet.ChainTooDeep", "Animation set 'set' chain is deeper than %# at '%#' - the set is not loaded", kChainLimits._maxDepth, path );
            return nullptr;
        }
        if ( chain._mapLoaded.size() + chain._listLoading.size() >= kChainLimits._maxCount )
        {
            SW_LOG_ERROR_ID( "AnimationSet.TooManyChainedSets", "Animation set reaches more than %# sets through 'set' at '%#' - the set is not loaded", kChainLimits._maxCount, path );
            return nullptr;
        }
        const AssetID assetID{ path };
        string        text;
        if ( AssetIO::readTextAssetOrLog( assetID, "'set' 이 가리키는 애니메이션 세트", text ) == false )
            return nullptr;
        chain._listLoading.push_back( key );
        AnimationSet loaded;
        const bool   bParsed = loaded.parseChained( text, path, depth, AssetComposer::forSchema( &AnimationSetInternal::makeInheritanceSchema ).withAsset( assetID ), chain );
        chain._listLoading.pop_back();
        if ( bParsed == false )
            return nullptr;
        return &chain._mapLoaded.emplace( key, std::move( loaded ) ).first->second;
    }

    bool AnimationSet::parseChained( string_view xml, string_view sourceLabel, uint32 depth, const AssetComposer& context, ChainLoad& chain )
    {
        // 바탕은 공통 상속(`_base`)이 펼친다 — 같은 이름은 합치고(`_op="Replace"` 는 바꾸고) `_op="Remove"` 는 뺀다. 쿠킹본은 이미 펼친 한 벌이다.
        XMLDocument document;
        if ( DataDocumentUtil::parseComposed( document, xml, sourceLabel, context ) == false )
            return false;
        const XMLNode root = document.getRoot( AnimationSetInternal::kRootName );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "AnimationSet.NotASet", "'%#' is not an animation set", sourceLabel );
            return false;
        }
        if ( AssetXMLFormat::upgradeToCurrentXMLVersion( kAssetType, root ) == false )
            return false;
        // 모양 판정은 문맥에 적고 이 세트를 버리는 자리에서 낸다. 사슬의 다른 세트는 따로 알린다.
        ValidationContext issues( sourceLabel );
        const auto [rootParams, bRootRead] = XMLFields::readProperties<AnimationSetRootParams>( root, issues );
        if ( bRootRead == false )
            return issues.report();

        set<string> uniqueSeen;
        for ( const AnimationSetClipParams& params : rootParams._listClip )
        {
            const string name = StringUtil::toLower( params._name.c_str() );
            if ( StringUtil::contains( name, "/" ) )
            {
                issues.addError( "AnimationSet.NameHasPath", "clip name '%#' holds a path - a name with '/' means a clip file to the animator", name.c_str() );
                return issues.report();
            }
            if ( uniqueSeen.insert( name ).second == false )
            {
                issues.addError( "AnimationSet.DuplicateClip", "the set lists clip '%#' twice", name.c_str() );
                return issues.report();
            }
            if ( params._path.empty() == params._set.empty() )
            {
                issues.addError( "AnimationSet.ClipNeedsOneSource", "clip '%#' must have exactly one of path and set (a line of the other kind over a base line needs _op=\"Replace\")", name.c_str() );
                return issues.report();
            }
            if ( params._path.empty() == false && params._retarget.empty() == false )
            {
                issues.addError( "AnimationSet.RetargetNeedsSet", "clip '%#' has retarget with a path - name the source clip by set (and source) so the import can bake it", name.c_str() );
                return issues.report();
            }
            if ( params._path.empty() == false )
            {
                insertEntry( Entry{ name, string( params._path.path() ) } );
                continue;
            }
            const AnimationSet* const pOther = loadChained( params._set, depth + 1, chain );
            if ( pOther == nullptr )
                return false;
            const string        sourceName = params._source.empty() ? name : StringUtil::toLower( params._source.c_str() );
            const string* const pClipPath  = pOther->findClipPath( hashed_string( string_view{ sourceName } ) );
            if ( pClipPath == nullptr )
            {
                issues.addError( "AnimationSet.ClipNotInSet", "clip '%#' is not in set '%#'", sourceName.c_str(), params._set.c_str() );
                return issues.report();
            }
            if ( params._retarget.empty() )
            {
                insertEntry( Entry{ name, *pClipPath } );
                continue;
            }
            insertEntry( Entry{ name, AnimationSetInternal::makeRetargetedClipPath( params._retarget, *pClipPath ), string( params._retarget.path() ), *pClipPath } );
        }
        return true;
    }

    SW_SHARED_ASSET_CACHE( AnimationSet, AnimationSet, AnimationSet::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<AnimationSet>( MemoryTag::Animation ) ) );
} // namespace sw

#include "AnimationSet.cpp.gen.inl"
