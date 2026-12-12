#include "pch.h"

#include "Engine/Animation/AnimationSet.h"

#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Retarget/RetargetProfile.h"
#include "Engine/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"
#include "Engine/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 셋 XML 의 원소 이름입니다. */
        struct AnimationSetInternal
        {
            static constexpr const utf8* kRootName = "AnimationSet";
            static constexpr const utf8* kClipName = "clip";

            /** @brief 상속 규칙입니다. 루트의 자식이 곧 이름을 열쇠로 하는 목록입니다. */
            static DataInheritanceSchema makeInheritanceSchema()
            {
                DataInheritanceSchema schema{ kRootName };
                schema._keyAttribute = "name";
                schema._listKeptAttribute.emplace_back( "formatVersion" );
                return schema;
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
        const auto   it      = std::lower_bound( _listEntry.begin(), _listEntry.end(), lowered, []( const AnimationSetEntry& entry, const string& key )
               { return entry._name < key; } );
        return it != _listEntry.end() && it->_name == lowered ? &it->_clipPath : nullptr;
    }

    void AnimationSet::insertEntry( string name, string clipPath )
    {
        const auto it = std::lower_bound( _listEntry.begin(), _listEntry.end(), name, []( const AnimationSetEntry& entry, const string& key )
        { return entry._name < key; } );
        if ( it != _listEntry.end() && it->_name == name )
        {
            it->_clipPath = std::move( clipPath );
            return;
        }
        _listEntry.insert( it, AnimationSetEntry{ std::move( name ), std::move( clipPath ) } );
    }

    void AnimationSet::setClip( string_view name, string_view clipPath )
    {
        insertEntry( StringUtil::toLower( name ), string( clipPath ) );
    }

    string AnimationSet::saveToString() const
    {
        XMLDocument   document;
        const XMLNode root = document.appendRoot( AnimationSetInternal::kRootName );
        AssetXMLFormat::writeXMLVersion( root, kAssetType._formatVersion );
        for ( const AnimationSetEntry& entry : _listEntry )
        {
            AnimationSetClipParams params;
            params._name = entry._name;
            params._path = entry._clipPath;
            XMLFields::writeProperties( root.appendChild( AnimationSetInternal::kClipName ), params );
        }
        return document.saveToString();
    }

    bool AnimationSet::loadFromDetachedText( string_view xml, string_view sourceLabel )
    {
        const AssetComposeContext context = AssetComposeContext::forSchema( &AnimationSetInternal::makeInheritanceSchema );
        ChainLoad                 chain;
        return StagedRead::into( *this, [&]( AnimationSet& staged )
        { return staged.parseChained( xml, sourceLabel, 0, context, chain ); } );
    }

    bool AnimationSet::loadFromAsset( const AssetID& assetID )
    {
        string text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "AnimationSet.CouldNotRead", "Animation set '%#' could not be read", assetID.view() );
            return false;
        }
        const AssetComposeContext context = AssetComposeContext::forSchema( &AnimationSetInternal::makeInheritanceSchema ).withAsset( assetID );
        ChainLoad                 chain;
        chain._listLoading.emplace_back( assetID.view() );
        return StagedRead::into( *this, [&]( AnimationSet& staged )
        { return staged.parseChained( text, assetID.view(), 0, context, chain ); } );
    }

    const AnimationSet* AnimationSet::loadChained( string_view path, uint32 depth, ChainLoad& chain )
    {
        const string key{ path };
        const auto   itLoaded = chain._mapLoaded.find( key );
        if ( itLoaded != chain._mapLoaded.end() )
            return &itLoaded->second;
        if ( std::find( chain._listLoading.begin(), chain._listLoading.end(), key ) != chain._listLoading.end() )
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
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "AnimationSet.ChainNotFound", "Animation set '%#' could not be read - the set that points at it is not loaded", path );
            return nullptr;
        }
        chain._listLoading.push_back( key );
        AnimationSet loaded;
        const bool   bParsed = loaded.parseChained( text, path, depth, AssetComposeContext::forSchema( &AnimationSetInternal::makeInheritanceSchema ).withAsset( assetID ), chain );
        chain._listLoading.pop_back();
        if ( bParsed == false )
            return nullptr;
        return &chain._mapLoaded.emplace( key, std::move( loaded ) ).first->second;
    }

    bool AnimationSet::parseChained( string_view xml, string_view sourceLabel, uint32 depth, const AssetComposeContext& context, ChainLoad& chain )
    {
        // 바탕은 공통 상속(`_base`)이 펼친다 — 같은 이름은 합치고(`_op="Replace"` 는 바꾸고) `_op="Remove"` 는 뺀다. 쿠킹본은 이미 펼친 한 벌이다.
        string flatText;
        bool   bComposed = false; // 펼치지 않으면 flatText 는 빈 채로 남는다
        if ( AssetComposer::compose( xml, sourceLabel, context, flatText, bComposed ) == false )
            return false;
        XMLDocument document;
        if ( document.parse( flatText.empty() ? xml : string_view{ flatText } ) == false )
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
        if ( XMLReadUtil::hasOnlyKnownNames( root, { "formatVersion" }, { AnimationSetInternal::kClipName }, issues ) == false )
            return issues.report();

        vector<string> listSeen;
        for ( XMLNode item = root.findChild( AnimationSetInternal::kClipName ); item; item = item.findNextSibling( AnimationSetInternal::kClipName ) )
        {
            auto [params, bParamsRead] = XMLFields::readProperties<AnimationSetClipParams>( item, issues );
            if ( bParamsRead == false )
                return issues.report();
            const string name = StringUtil::toLower( params._name.c_str() );
            if ( StringUtil::contains( name, "/" ) )
            {
                issues.addError( "AnimationSet.NameHasPath", "clip name '%#' holds a path - a name with '/' means a clip file to the animator", name.c_str() );
                return issues.report();
            }
            if ( std::find( listSeen.begin(), listSeen.end(), name ) != listSeen.end() )
            {
                issues.addError( "AnimationSet.DuplicateClip", "the set lists clip '%#' twice", name.c_str() );
                return issues.report();
            }
            listSeen.push_back( name );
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
                insertEntry( name, params._path.path() );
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
                insertEntry( name, *pClipPath );
                continue;
            }
            insertEntry( name, makeRetargetedClipPath( params._retarget, *pClipPath ) );
            AnimationSetEntry& entry  = *std::find_if( _listEntry.begin(), _listEntry.end(), [&name]( const AnimationSetEntry& item )
             { return item._name == name; } );
            entry._retargetProfile    = params._retarget.path();
            entry._retargetSourceClip = *pClipPath;
        }
        return true;
    }

    string AnimationSet::makeRetargetedClipPath( string_view profilePath, string_view sourceClipPath )
    {
        string profileName{ PathText::getFileNamePart( profilePath ) };
        profileName = profileName.substr( 0, profileName.find( '.' ) ); // `kaykit_to_ubc.retarget.xml` → `kaykit_to_ubc`
        return PathText::joinPath( PathText::joinPath( engine::getSubsystem<EngineConfig>()._retargetedClipFolder.get(), profileName ), PathText::getFileNamePart( sourceClipPath ) );
    }

} // namespace sw

namespace sw
{
    SW_SHARED_ASSET_CACHE( AnimationSet, AnimationSet, AnimationSet::kAssetType.withLoader( AssetTypeLoader::of<AnimationSet>( MemoryTag::Animation ) ) );
} // namespace sw
