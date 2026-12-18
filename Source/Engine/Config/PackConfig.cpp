#include "pch.h"

#include "Engine/Config/PackConfig.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Content/Pack/PackStreamWriter.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct PackConfigInternal
        {
            /**
             * @brief 게임 몫의 팩 @p listRoot 의 규칙 하나(@p gameRule)를 @p inoutList 에 합칩니다. 이름(@p getName)이 같은 엔진 규칙은 지우지 않고 그 팩들을 빼고,
             *        게임 규칙은 그 팩들에만 닿게 덧붙인다. 같은 게임이 같은 이름을 이미 합쳤으면 그것을 덮는다.
             */
            template <typename RuleType, typename NameGetter>
            static void mergeScoped( vector<RuleType>& inoutList, RuleType gameRule, const vector<string>& listRoot, NameGetter&& getName )
            {
                for ( RuleType& existing : inoutList )
                {
                    if ( getName( existing ) != getName( gameRule ) )
                        continue;
                    if ( existing._scope._listPackRoot == listRoot )
                    {
                        gameRule._scope._listPackRoot = listRoot;
                        existing                      = std::move( gameRule ); // 같은 게임이 다시 합친다
                        return;
                    }
                    // 엔진 규칙은 이 게임 몫의 팩에서만 물러난다. 같은 게임을 다시 합치면 이미 물러나 있다
                    if ( existing._scope._listPackRoot.empty() == false )
                        continue;
                    for ( const string& root : listRoot )
                    {
                        if ( VectorUtil::contains( existing._scope._listExcludedPackRoot, root ) == false )
                            existing._scope._listExcludedPackRoot.push_back( root );
                    }
                }
                gameRule._scope._listPackRoot = listRoot;
                inoutList.push_back( std::move( gameRule ) );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool PackCookRules::mergeGameRules( const vector<string>& listGamePackRoot, const GameCookRules& gameRules )
    {
        vector<string> listRoot;
        for ( const string& gamePackRoot : listGamePackRoot )
        {
            listRoot.push_back( PathText::trimTrailingSlashes( gamePackRoot ) );
        }
        if ( listRoot.empty() || VectorUtil::contains( listRoot, string{} ) )
        {
            SW_LOG_ERROR_ID( "PackCookRules.EmptyGamePackRoot", "Game cook rules need the game's packs and none of them may be empty (%# given) - the rules are not merged", listGamePackRoot.size() );
            return false;
        }
        // 게임 규칙의 패턴은 엔진 규칙과 같은 에셋 id 이고, 그 게임 몫의 팩 안이어야 한다 — 밖을 가리키면 다른 게임 팩에 새거나 아무것도 고르지 않는다.
        for ( const PackAlwaysCookRule& gameRule : gameRules._listAlwaysCook )
        {
            for ( const vector<string>* pListPattern : { &gameRule._listPattern, &gameRule._listExcludePattern } )
            {
                for ( const string& pattern : *pListPattern )
                {
                    if ( PackRuleScope::isUnderAny( pattern, listRoot ) )
                        continue;
                    SW_LOG_ERROR_ID( "PackCookRules.PatternOutsideGamePacks", "Game cook rule '%#' pattern '%#' is not inside the game's packs (game pack and its <Depends>) - the rules are not merged",
                                     gameRule._name, pattern );
                    return false;
                }
            }
        }
        for ( const PackAlwaysCookRule& gameRule : gameRules._listAlwaysCook )
        {
            PackConfigInternal::mergeScoped( _listAlwaysCook, gameRule, listRoot, []( const PackAlwaysCookRule& rule ) -> const string&
            { return rule._name; } );
        }
        for ( const PackEntryIDField& gameField : gameRules._listEntryIDField )
        {
            PackConfigInternal::mergeScoped( _listEntryIDField, gameField, listRoot, []( const PackEntryIDField& field ) -> const string&
            { return field._field; } );
        }
        return true;
    }

    void PackCompressionSettings::validate( ValidationContext& context ) const
    {
        if ( ( _blockSize & ( _blockSize - 1 ) ) != 0 )
            context.addError( "PackConfig.BlockSizeNotPowerOfTwo", "_compression._blockSize %# is not a power of two", _blockSize );
        if ( CompressionCodecKindInfo::isLevelSupported( _codec, _level ) == false )
            context.addError( "PackConfig.LevelOutOfCodecRange", "_compression._level %# is outside what codec %# accepts", _level, getEnumName( _codec ) );
    }

    bool PackChunkRule::isValidName( string_view name )
    {
        bool bValid = name.empty() == false;
        for ( const utf8 letter : name )
        {
            bValid = bValid && ( CharUtil::isAlphaNumeric( letter ) || CharUtil::isAnyOf( letter, "_-" ) );
        }
        return bValid;
    }

    void PackCompressionSettings::applyTo( PackWriterDesc& inoutDesc ) const
    {
        inoutDesc._compression      = _codec;
        inoutDesc._compressionLevel = _level;
        inoutDesc._blockSize        = _blockSize;
        inoutDesc._writeWindowBytes = _writeWindowBytes;
    }

    void PackSplitSettings::validate( ValidationContext& context ) const
    {
        for ( size_t ruleIndex = 0; ruleIndex < _listChunkRule.size(); ++ruleIndex )
        {
            const string& name       = _listChunkRule[ruleIndex]._name;
            bool          bDuplicate = false;
            for ( size_t otherIndex = 0; otherIndex < ruleIndex; ++otherIndex )
            {
                bDuplicate = bDuplicate || StringUtil::equals( _listChunkRule[otherIndex]._name, name, TextCase::IgnoreCase );
            }
            if ( PackChunkRule::isValidName( name ) == false || bDuplicate )
                context.addError( "PackConfig.ChunkNameInvalid", "_split chunk name '%#' must be unique and use letters, digits, '_' and '-'", name );
        }
    }

    void PackConfig::validate( ValidationContext& context ) const
    {
        _compression.validate( context );
        _split.validate( context );
    }
} // namespace sw

namespace sw
{
    ScanDepth PackExcludeRule::getDepth() const
    {
        return _bRecursive ? ScanDepth::Recursive : ScanDepth::TopOnly;
    }

    expected<PackEntryStorage> PackEntryStorageRule::select( string_view relativePath, const vector<string>& listStoredExtension )
    {
        for ( const string& extension : listStoredExtension )
        {
            if ( StringUtil::endsWith( relativePath, extension, TextCase::IgnoreCase ) )
                return PackEntryStorage::Stored;
        }
        if ( StringUtil::endsWith( relativePath, kRangeReadExtension, TextCase::IgnoreCase ) )
        {
            SW_LOG_ERROR_ID( "PackEntryStorageRule.CompressedTextureEntry", "Pack: '%#' would be block-compressed - mip streaming reads texture ranges; add '.dds' to the stored extensions",
                             relativePath );
            return unexpected( Error{ ErrorKind::InvalidArgument, "a range-read texture must be stored uncompressed", relativePath } );
        }
        return PackEntryStorage::Blocks;
    }
} // namespace sw
