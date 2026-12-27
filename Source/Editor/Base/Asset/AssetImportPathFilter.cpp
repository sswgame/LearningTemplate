#include "pch.h"

#include "Editor/Base/Asset/AssetImportPathFilter.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

namespace sw::editor
{
    namespace
    {
        struct AssetImportPathFilterInternal
        {
            /** @brief 경로 하나를 `/마디/` 로 다듬어 제자리에 둡니다. 마디가 없으면 false 입니다. */
            static bool normalizePath( string& inoutPath )
            {
                const string_view trimmed = StringUtil::trim( inoutPath );
                size_t            begin   = 0;
                size_t            end     = trimmed.size();
                while ( begin < end && trimmed[begin] == '/' )
                {
                    ++begin;
                }
                while ( end > begin && trimmed[end - 1] == '/' )
                {
                    --end;
                }
                if ( begin == end )
                    return false;
                StringBuilder<constant::buffer::kMax256> segmentBuilder;
                segmentBuilder.appendFormat( "/%#/", trimmed.substr( begin, end - begin ) );
                inoutPath = segmentBuilder.toString();
                return true;
            }

            static bool normalizeList( vector<string>& inoutPaths )
            {
                bool bAllValid = true;
                for ( string& path : inoutPaths )
                {
                    bAllValid = normalizePath( path ) && bAllValid;
                }
                return bAllValid;
            }

            /** @brief 다듬은 경로 목록(`/마디/`) 중 하나가 디렉터리 안에 마디 경계로 들어 있는지 봅니다. @p dirHaystack 은 앞뒤에 `/` 를 붙인 디렉터리입니다. */
            static bool containsAnyPath( const vector<string>& canonicalPaths, string_view dirHaystack )
            {
                return ContainerUtil::containsIf( canonicalPaths, [&]( const string& path )
                { return StringUtil::contains( dirHaystack, path, TextCase::IgnoreCase ); } );
            }
        };
    } // namespace

    bool AssetImportPathFilter::normalizePaths()
    {
        const bool bIncludeValid = AssetImportPathFilterInternal::normalizeList( _includePaths );
        const bool bExcludeValid = AssetImportPathFilterInternal::normalizeList( _excludePaths );
        return bIncludeValid && bExcludeValid;
    }

    bool AssetImportPathFilter::matchesPath( string_view relativePath ) const
    {
        const string                             normalized = PathUtil::normalizeSeparators( relativePath );
        StringBuilder<constant::buffer::kMax256> haystackBuilder;
        haystackBuilder.appendFormat( "/%#/", PathUtil::getFolderPart( normalized ) );
        const string_view dirHaystack = haystackBuilder.view();

        if ( AssetImportPathFilterInternal::containsAnyPath( _excludePaths, dirHaystack ) )
            return false;
        if ( StringUtil::matchesAnyPathPattern( _excludePatterns, normalized ) )
            return false;
        if ( _includePaths.empty() == false && AssetImportPathFilterInternal::containsAnyPath( _includePaths, dirHaystack ) == false )
            return false;
        if ( _includePatterns.empty() == false && StringUtil::matchesAnyPathPattern( _includePatterns, normalized ) == false )
            return false;
        return true;
    }

    bool AssetImportPathFilter::isCatchAll() const
    {
        return _includePatterns.empty() && _includePaths.empty() && _excludePatterns.empty() && _excludePaths.empty();
    }

    string_view AssetImportPathFilter::findSingleFilePattern() const
    {
        for ( const string& pattern : _includePatterns )
        {
            if ( pattern.find_first_of( "*?" ) == string::npos )
                return pattern;
        }
        return {};
    }

    void AssetImportPathFilter::reportRuleRejected( const string& error )
    {
        SW_LOG_ERROR_ID( "AssetImportConfig.ImportRuleRejected", "%#", error.c_str() );
    }

    bool AssetImportPathFilter::readMetaOverrides( const AbsolutePath& sourcePath, vector<AssetImportOverride>& outOverrides )
    {
        outOverrides.clear();
        AssetMeta meta;
        if ( readSourceMeta( sourcePath, meta ) == false )
            return false;
        outOverrides = std::move( meta._importOverrides );
        return true;
    }

    bool AssetImportPathFilter::readSourceMeta( const AbsolutePath& sourcePath, AssetMeta& outMeta )
    {
        outMeta                     = AssetMeta{};
        const AbsolutePath metaPath = AssetMeta::makePath( sourcePath );
        string             text;
        const ReadResult   read = FileUtil::readOptionalTextFile( metaPath, text );
        if ( read == ReadResult::Missing )
            return true;
        if ( read == ReadResult::Invalid || outMeta.parseXML( text, metaPath.str() ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetImportConfig.MetaUnreadable", "Could not read the import overrides of '%#' - fix its .meta before importing", metaPath.c_str() );
            outMeta = AssetMeta{};
            return false;
        }
        return true;
    }

    bool AssetImportPathFilter::isSelectorKey( string_view key )
    {
        return key == "name" || key == "filter" || key == "inherits";
    }

    expected<void> AssetImportPathFilter::makeOverrideObject( const vector<AssetImportOverride>& overrides, JSONDocument& outDoc )
    {
        StringBuilder<constant::buffer::kMax1024> text;
        text.append( '{' );
        for ( size_t index = 0; index < overrides.size(); ++index )
        {
            const AssetImportOverride& item       = overrides[index];
            const bool                 bNameValid = item._key.empty() == false && VectorUtil::allOf( item._key, CharUtil::isIdentifierChar<utf8> );
            const bool                 bForbidden = isSelectorKey( item._key );
            const auto                 itEnd      = overrides.begin() + static_cast<ptrdiff_t>( index );
            const bool                 bRepeated  = std::any_of( overrides.begin(), itEnd, [&item]( const AssetImportOverride& other )
            { return other._key == item._key; } );
            const bool                 bRuleKey   = bNameValid && bForbidden == false && bRepeated == false;
            if ( bRuleKey == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "an import override names no setting (a rule key other than name and filter, written once)", string_view{ item._key } } );
            // 값 하나씩 따로 읽어 본다 — `1, "filter": …` 같은 글이 다른 칸을 끼워 넣지 못한다.
            JSONDocument                             check;
            StringBuilder<constant::buffer::kMax256> valueBuilder;
            valueBuilder.appendFormat( "{\"v\":%#}", item._value );
            if ( check.tryParse( valueBuilder.view() ) == false || check.getRoot().getMemberNames().size() != 1 )
                return unexpected( Error{ ErrorKind::InvalidArgument, "an import override value is not one JSON value (strings are quoted: \"raw\")", string_view{ item._key } } );
            text.appendFormat( "%#\"%#\":%#", ( index == 0 ? "" : "," ), item._key, item._value );
        }
        text.append( '}' );
        if ( outDoc.parse( text.view() ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the import overrides are not one JSON object" } );
        return {};
    }
} // namespace sw::editor
