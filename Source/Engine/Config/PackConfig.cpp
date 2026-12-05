#include "pch.h"

#include "Engine/Config/PackConfig.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct PackConfigInternal
        {
            /**
             * @brief 게임 @p root 의 규칙 하나(@p gameRule)를 @p inoutList 에 합칩니다. 이름(@p getName)이 같은 엔진 규칙은 지우지 않고 그 게임 팩을 빼고,
             *        게임 규칙은 그 게임 팩에만 닿게 덧붙인다. 같은 게임이 같은 이름을 이미 합쳤으면 그것을 덮는다.
             */
            template <typename RuleType, typename NameGetter>
            static void mergeScoped( vector<RuleType>& inoutList, RuleType gameRule, const string& root, NameGetter&& getName )
            {
                for ( RuleType& existing : inoutList )
                {
                    if ( getName( existing ) != getName( gameRule ) )
                        continue;
                    if ( existing._scope._packRoot == root )
                    {
                        gameRule._scope._packRoot = root;
                        existing                  = std::move( gameRule ); // 같은 게임이 다시 합친다
                        return;
                    }
                    // 엔진 규칙은 이 게임 팩에서만 물러난다. 같은 게임을 다시 합치면 이미 물러나 있다
                    if ( existing._scope._packRoot.empty() && VectorUtil::contains( existing._scope._listExcludedPackRoot, root ) == false )
                        existing._scope._listExcludedPackRoot.push_back( root );
                }
                gameRule._scope._packRoot = root;
                inoutList.push_back( std::move( gameRule ) );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool PackCookRules::mergeGameRules( string_view gamePackRoot, const GameCookRules& gameRules )
    {
        const string root = PathText::trimTrailingSlashes( gamePackRoot );
        if ( root.empty() )
        {
            SW_LOG_ERROR_ID( "PackCookRules.EmptyGamePackRoot", "Game cook rules need the game pack root (got '%#') - the rules are not merged", gamePackRoot );
            return false;
        }
        for ( const PackAlwaysCookRule& gameRule : gameRules._listAlwaysCook )
        {
            // 게임 규칙의 패턴은 담을 것 · 뺄 것 모두 그 게임 팩 루트 기준이다 — 루트를 붙인다(닿는 범위는 `_scope` 가 따로 막는다).
            PackAlwaysCookRule scoped = gameRule;
            for ( vector<string>* pListPattern : { &scoped._listPattern, &scoped._listExcludePattern } )
            {
                for ( string& pattern : *pListPattern )
                {
                    StringBuilder<constant::buffer::kMax256> builder;
                    builder.appendFormat( "%#/%#", root, pattern );
                    pattern = string( builder.view() );
                }
            }
            PackConfigInternal::mergeScoped( _listAlwaysCook, std::move( scoped ), root, []( const PackAlwaysCookRule& rule ) -> const string&
            { return rule._name; } );
        }
        for ( const PackEntryIDField& gameField : gameRules._listEntryIDField )
        {
            PackConfigInternal::mergeScoped( _listEntryIDField, gameField, root, []( const PackEntryIDField& field ) -> const string&
            { return field._field; } );
        }
        return true;
    }

    void PackCompressionSettings::validate( ValidationContext& context ) const
    {
        if ( ( _blockSize & ( _blockSize - 1 ) ) != 0 )
            context.addError( "PackConfig.BlockSizeNotPowerOfTwo", "_compression._blockSize %# is not a power of two", _blockSize );
    }

    void PackConfig::validate( ValidationContext& context ) const
    {
        _compression.validate( context );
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
