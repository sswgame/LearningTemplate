#include "pch.h"

#include "Editor/Base/Localization/TranslationMemory.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/Text/Localization/CultureInfo.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 번역 메모리 파일의 `<entry source text>` 한 줄입니다. */
    REFLECT()
    struct TranslationMemoryEntryData
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _source{};
        PROPERTY( Required )
        string _text{};
    };

    /** @brief 번역 메모리 파일 루트(`<TranslationMemory culture><entries><entry …/></entries>`)입니다. 빈 메모리도 `<entries>` 는 적는다. */
    REFLECT()
    struct TranslationMemoryFileData
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _culture{};
        PROPERTY( Required, ItemElement = "entry", Name = "entries" )
        vector<TranslationMemoryEntryData> _listEntry{};
    };

    namespace
    {
        struct TranslationMemoryInternal
        {
            static constexpr float32 kNormalizedMatchScore = 0.99f; ///< 공백 · 대소문자만 다른 원문의 일치 점수

            static void decodeCodepoints( string_view text, vector<uint32>& outListCodepoint )
            {
                outListCodepoint.clear();
                for ( size_t offset = 0; offset < text.size(); )
                {
                    outListCodepoint.push_back( StringUtil::decodeUTF8( text, offset ) );
                }
            }

            static bool isTrailingPunctuation( utf8 character )
            {
                return character == '.' || character == '!' || character == '?' || character == ':' || character == ';' || character == ',';
            }

            /** @brief 글자(코드포인트) 열 둘의 레벤슈타인 유사도입니다. 두 줄 표(@p inoutListLastRow · @p inoutListThisRow)는 부른 쪽이 후보마다 다시 쓰도록 빌려 준다. */
            static float32 computeSimilarity( const vector<uint32>& listLeft, const vector<uint32>& listRight, vector<uint32>& inoutListLastRow, vector<uint32>& inoutListThisRow )
            {
                const size_t longer = listLeft.size() > listRight.size() ? listLeft.size() : listRight.size();
                if ( longer == 0 )
                    return 1.0f;

                inoutListLastRow.resize( listRight.size() + 1 );
                inoutListThisRow.resize( listRight.size() + 1 );
                for ( size_t column = 0; column <= listRight.size(); ++column )
                {
                    inoutListLastRow[column] = static_cast<uint32>( column );
                }
                for ( size_t row = 1; row <= listLeft.size(); ++row )
                {
                    inoutListThisRow[0] = static_cast<uint32>( row );
                    for ( size_t column = 1; column <= listRight.size(); ++column )
                    {
                        const uint32 substitution = inoutListLastRow[column - 1] + ( listLeft[row - 1] == listRight[column - 1] ? 0u : 1u );
                        const uint32 deletion     = inoutListLastRow[column] + 1u;
                        const uint32 insertion    = inoutListThisRow[column - 1] + 1u;
                        uint32       best         = substitution < deletion ? substitution : deletion;
                        best                      = best < insertion ? best : insertion;
                        inoutListThisRow[column]  = best;
                    }
                    inoutListLastRow.swap( inoutListThisRow );
                }
                const float32 distance = static_cast<float32>( inoutListLastRow[listRight.size()] );
                return 1.0f - distance / static_cast<float32>( longer );
            }

            /** @brief 비교용으로 정규화합니다. ASCII 소문자로 바꾸고, 공백 묶음을 하나로 줄이고, 앞뒤 공백과 끝 문장부호(. ! ? : …)를 뗍니다. */
            static string normalizeSource( string_view source )
            {
                string normalized;
                bool   bPendingSpace{ false };
                for ( const utf8 character : StringUtil::trim( source ) )
                {
                    const bool bSpace = character == ' ' || character == '\t' || character == '\n' || character == '\r';
                    if ( bSpace )
                    {
                        bPendingSpace = normalized.empty() == false;
                        continue;
                    }
                    if ( bPendingSpace )
                        normalized.push_back( ' ' );
                    bPendingSpace = false;
                    normalized.push_back( CharUtil::toLower( character ) );
                }
                while ( normalized.empty() == false && TranslationMemoryInternal::isTrailingPunctuation( normalized.back() ) )
                {
                    normalized.pop_back();
                }
                return normalized;
            }
        };
    } // namespace

    expected<void> TranslationMemory::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        XMLDocument    document;
        XMLNode        root;
        expected<void> parsed = XMLReadUtil::parseRootOrError( document, xmlText, sourceName, "TranslationMemory", root );
        if ( parsed.has_value() == false )
            return parsed;
        // 모르는 이름은 문맥에 적고 오류 값을 돌려주기 전에 낸다.
        ValidationContext context( sourceName );
        const auto        rootRead = XMLFields::readProperties<TranslationMemoryFileData>( root, context );
        if ( rootRead._bValid == false )
        {
            (void)context.report(); // 어느 칸 · 원소가 틀렸는지는 로그에 있다
            return unexpected( Error{ ErrorType::InvalidArgument, "needs <TranslationMemory culture=\"…\"><entries><entry source=\"…\" text=\"…\"/></entries></TranslationMemory> and nothing else", sourceName } );
        }
        map<string, Entry> mapPair;
        for ( const TranslationMemoryEntryData& entry : rootRead._value._listEntry )
        {
            mapPair[entry._source] = Entry{ entry._text, TranslationMemoryInternal::normalizeSource( entry._source ) };
        }
        _culture         = CultureTable::normalizeCode( rootRead._value._culture );
        _mapSourceToText = std::move( mapPair );
        return {};
    }

    expected<void> TranslationMemory::loadFromFile( const DiskPath& absolutePath )
    {
        string text;
        if ( FileUtil::readTextFile( absolutePath, text ).has_value() == false )
            return unexpected( Error{ ErrorType::NotFound, "cannot read the file", absolutePath.str() } );
        return loadFromDetachedText( text, absolutePath.str() );
    }

    string TranslationMemory::saveToString() const
    {
        XMLDocument               document;
        const XMLNode             root = document.appendRoot( "TranslationMemory" );
        TranslationMemoryFileData file;
        file._culture = _culture;
        file._listEntry.reserve( _mapSourceToText.size() );
        for ( const auto& [source, stored] : _mapSourceToText )
        {
            file._listEntry.push_back( TranslationMemoryEntryData{ source, stored._text } );
        }
        XMLFields::writeProperties( root, file );
        return document.saveToString();
    }

    bool TranslationMemory::saveToFile( const AbsolutePath& absolutePath ) const
    {
        return ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules().writeAssetText( absolutePath, saveToString() );
    }

    bool TranslationMemory::addPair( string_view source, string_view text )
    {
        if ( source.empty() || text.empty() )
            return false;
        const auto it = _mapSourceToText.find( source );
        if ( it != _mapSourceToText.end() && string_view( it->second._text ) == text )
            return false;
        _mapSourceToText[string( source )] = Entry{ string( text ), TranslationMemoryInternal::normalizeSource( source ) };
        return true;
    }

    bool TranslationMemory::tryGetBestMatch( string_view source, TranslationMemoryMatch& outMatch, float32 minScore ) const
    {
        outMatch      = TranslationMemoryMatch{};
        const auto it = _mapSourceToText.find( source );
        if ( it != _mapSourceToText.end() )
        {
            outMatch._text          = it->second._text;
            outMatch._matchedSource = it->first;
            outMatch._score         = 1.0f;
            outMatch._bExact        = true;
            return true;
        }
        const string normalized = TranslationMemoryInternal::normalizeSource( source );
        // 질의는 한 번만 풀고 후보마다 같은 버퍼를 다시 쓴다 — 후보 수 × (풀기 2 + 표 2 할당)을 없앤다.
        vector<uint32> listQuery;
        vector<uint32> listCandidate;
        vector<uint32> listLastRow;
        vector<uint32> listThisRow;
        TranslationMemoryInternal::decodeCodepoints( normalized, listQuery );
        float32 bestScore{ 0.0f };
        for ( const auto& [candidateSource, stored] : _mapSourceToText )
        {
            // 길이가 크게 다르면 편집 거리를 계산하지 않는다. 유사도의 상한이 짧은 쪽 / 긴 쪽이다.
            const bool    bCandidateShorter = candidateSource.size() < source.size();
            const float32 shorter           = static_cast<float32>( bCandidateShorter ? candidateSource.size() : source.size() );
            const float32 longer            = static_cast<float32>( bCandidateShorter ? source.size() : candidateSource.size() );
            if ( longer > 0.0f && shorter / longer < minScore )
                continue;
            const string& candidateNormalized = stored._normalizedSource;
            float32       score               = TranslationMemoryInternal::kNormalizedMatchScore;
            if ( candidateNormalized != normalized )
            {
                TranslationMemoryInternal::decodeCodepoints( candidateNormalized, listCandidate );
                score = TranslationMemoryInternal::computeSimilarity( listQuery, listCandidate, listLastRow, listThisRow );
            }
            if ( score > bestScore )
            {
                bestScore               = score;
                outMatch._text          = stored._text;
                outMatch._matchedSource = candidateSource;
                outMatch._score         = score;
            }
        }
        return bestScore >= minScore;
    }

    string TranslationMemory::findSourceOfText( string_view text ) const
    {
        for ( const auto& [source, stored] : _mapSourceToText )
        {
            if ( stored._text == text )
                return source;
        }
        return {};
    }

    float32 TranslationMemory::computeSimilarity( string_view lhs, string_view rhs )
    {
        vector<uint32> listLeft;
        vector<uint32> listRight;
        vector<uint32> listLastRow;
        vector<uint32> listThisRow;
        TranslationMemoryInternal::decodeCodepoints( lhs, listLeft );
        TranslationMemoryInternal::decodeCodepoints( rhs, listRight );
        return TranslationMemoryInternal::computeSimilarity( listLeft, listRight, listLastRow, listThisRow );
    }

    void TranslationMemory::setCulture( string_view culture )
    {
        _culture = CultureTable::normalizeCode( culture );
    }

    SW_ASSET_TYPE( TranslationMemory, TranslationMemory::kAssetType );
} // namespace sw

#include "TranslationMemory.cpp.gen.inl"
