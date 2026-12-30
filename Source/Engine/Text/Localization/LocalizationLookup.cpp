#include "pch.h"

#include "Engine/Text/Localization/LocalizationLookup.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Text/Localization/LocalizationProjectSet.h"
#include "Engine/Text/Localization/PseudoLocalizer.h"

namespace sw
{
    namespace
    {
        /// @brief 의사 문화권을 쓰는 구성인지입니다. 배포는 그 표를 짓지도 고르지도 않는다(배포 분기를 이 한 곳에 둔다).
        constexpr bool kPseudoCultures = build::kShipping == false;

        /**
         * @brief @p code 와 그 부모 코드들(`ko_kr` → `ko`)을 사슬 끝에 붙입니다(이미 있으면 건너뜀).
         * @details 로캘 맞추기다(CLDR 의 잘라 내기 폴백) — 문화권 데이터의 `_base` 상속과 다르다. `_base` 는 표를 읽을 때 합쳐 사라지고(쿠킹본도 같다), 읽은 값을 따라
         *          사슬이 갈리면 개발 실행과 쿠킹 실행이 다른 사슬을 본다.
         */
        void appendWithParents( string code, vector<string>& inoutListChain )
        {
            uint32 guard{ 0 };
            while ( code.empty() == false && guard < 8 )
            {
                ++guard;
                VectorUtil::addUnique( inoutListChain, code );
                code = CultureTable::makeParentCode( code );
            }
        }
    } // namespace

    LocalizationLookup::LocalizationLookup()
        : _cultureTable{}
        , _currentLanguage{}
        , _fallbackLanguage{ CultureTable::normalizeCode( constant::locale::kDefaultLanguage ) }
        , _textArena{}
        , _mapLanguageTable{}
        , _listAvailableLanguage{}
        , _listSourceCulture{}
        , _listLookupCulture{}
        , _currentCulture{ make_shared<const CultureInfo>() }
    {
    }

    void LocalizationLookup::rebuild( const LocalizationProjectSet& projects )
    {
        for ( auto& [code, pTable] : _mapLanguageTable )
        {
            pTable->clear();
        }
        _listSourceCulture.clear();
        _listAvailableLanguage.clear();

        for ( const MountedLocalizationProject& project : projects.getProjects() )
        {
            const string& sourceCulture = project._project._sourceCulture;
            _listSourceCulture.push_back( sourceCulture );
            StringTable& sourceTable = getOrCreateTable( sourceCulture );
            for ( const auto& [key, entry] : project._mapSource )
            {
                sourceTable.setStringByHash( LocalizationKeyIndex::computeHash( key ), entry._source );
            }
            for ( const TranslationTable& translation : project._listTranslation )
            {
                StringTable& table = getOrCreateTable( translation.getCulture() );
                for ( const auto& [key, entry] : translation.getEntries() )
                {
                    table.setStringByHash( LocalizationKeyIndex::computeHash( key ), entry._text );
                }
            }
            for ( const auto& [culture, cooked] : project._mapCookedTable )
            {
                StringTable& table = getOrCreateTable( culture );
                for ( const auto& [keyHash, text] : cooked.getTexts() )
                {
                    table.setStringByHash( keyHash, text );
                }
            }
            _listAvailableLanguage.insert( _listAvailableLanguage.end(), project._listCookedCulture.begin(), project._listCookedCulture.end() );
        }

        // 의사 문화권: 프로젝트 원문을 변환한다(길이와 하드코딩 찾기의 기준은 원문이다). 배포는 고르지 못하는 언어라 표를 짓지 않는다.
        vector<string> listCultureCode;
        if constexpr ( kPseudoCultures )
            _cultureTable.collectCultureCodes( listCultureCode );
        for ( const string& code : listCultureCode )
        {
            const CultureInfo* pCulture              = _cultureTable.findCulture( code );
            const bool         bSkipNonPseudoCulture = pCulture == nullptr || pCulture->isPseudo() == false || projects.getProjects().empty();
            if ( bSkipNonPseudoCulture )
                continue;
            StringTable& pseudoTable = getOrCreateTable( code );
            for ( const MountedLocalizationProject& project : projects.getProjects() )
            {
                for ( const auto& [key, entry] : project._mapSource )
                {
                    pseudoTable.setStringByHash( LocalizationKeyIndex::computeHash( key ), PseudoLocalizer::transform( entry._source, pCulture->_pseudoMode ) );
                }
                // 쿠킹본은 원문 문화권의 이진 표가 원문이다(원문 문화권은 늘 조회 사슬에 있어 읽혀 있다).
                const auto sourceIt = project._mapCookedTable.find( project._project._sourceCulture );
                if ( sourceIt == project._mapCookedTable.end() )
                    continue;
                for ( const auto& [keyHash, text] : sourceIt->second.getTexts() )
                {
                    pseudoTable.setStringByHash( keyHash, PseudoLocalizer::transform( text, pCulture->_pseudoMode ) );
                }
            }
        }

        // 낱개 테이블이 마지막이다. 프로젝트 위에 덮어쓴다.
        for ( const auto& [code, loose] : projects.getLooseTables() )
        {
            StringTable& table = getOrCreateTable( code );
            for ( const auto& [key, entry] : loose.getEntries() )
            {
                table.setStringByHash( LocalizationKeyIndex::computeHash( key ), entry._text );
            }
        }

        for ( const auto& [code, pTable] : _mapLanguageTable )
        {
            if ( pTable->empty() == false )
                _listAvailableLanguage.push_back( code );
        }
        if constexpr ( kPseudoCultures == false )
        {
            VectorUtil::removeIf( _listAvailableLanguage, [this]( const string& code )
            {
                const CultureInfo* pCulture = _cultureTable.findCulture( code );
                return pCulture != nullptr && pCulture->isPseudo();
            } );
        }
        VectorUtil::sortUnique( _listAvailableLanguage );
        rebuildChain();
    }

    void LocalizationLookup::setCultureTable( CultureTable cultureTable, const LocalizationProjectSet& projects )
    {
        _cultureTable = std::move( cultureTable );
        rebuild( projects );
    }

    void LocalizationLookup::setCurrentLanguage( string code )
    {
        _currentLanguage = std::move( code );
        rebuildChain();
    }

    void LocalizationLookup::setFallbackLanguage( string code )
    {
        _fallbackLanguage = std::move( code );
        rebuildChain();
    }

    void LocalizationLookup::rebuildChain()
    {
        _listLookupCulture.clear();
        appendWithParents( _currentLanguage, _listLookupCulture );
        appendWithParents( _fallbackLanguage, _listLookupCulture );
        for ( const string& sourceCulture : _listSourceCulture )
        {
            appendWithParents( sourceCulture, _listLookupCulture );
        }

        const CultureInfo* pCulture = _cultureTable.resolveCulture( _currentLanguage );
        if ( pCulture == nullptr )
            pCulture = _cultureTable.resolveCulture( _fallbackLanguage );
        _currentCulture = make_shared<const CultureInfo>( pCulture != nullptr ? *pCulture : CultureInfo{} );
    }

    StringTable& LocalizationLookup::getOrCreateTable( const string& code )
    {
        unique_ptr<StringTable>& pTable = _mapLanguageTable[code];
        if ( pTable == nullptr )
            pTable = make_unique<StringTable>( _textArena );
        return *pTable;
    }

    const utf8* LocalizationLookup::findByHash( uint64 keyHash ) const
    {
        for ( const string& code : _listLookupCulture )
        {
            const auto it = _mapLanguageTable.find( code );
            if ( it == _mapLanguageTable.end() )
                continue;
            const utf8* pFound = it->second->findByHash( keyHash );
            if ( StringUtil::isNullOrEmpty( pFound ) == false )
                return pFound;
        }
        return nullptr;
    }

    vector<string> LocalizationLookup::findFontFallback( string_view code ) const
    {
        vector<string> listChain;
        appendWithParents( code.empty() ? _currentLanguage : string( code ), listChain );
        appendWithParents( _fallbackLanguage, listChain );
        for ( const string& candidate : listChain )
        {
            const CultureInfo* pCulture = _cultureTable.findCulture( candidate );
            if ( pCulture != nullptr && pCulture->_listFont.empty() == false )
                return pCulture->_listFont;
        }
        return {};
    }
} // namespace sw
