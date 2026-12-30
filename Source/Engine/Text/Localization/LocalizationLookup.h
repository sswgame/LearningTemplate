/**
 * @file LocalizationLookup.h
 * @brief 키 해시를 지금 언어의 글로 바꾸는 조회 표입니다. 문화권 테이블과 언어, 거기서 정해지는 조회 사슬 · 실행 테이블 · 고를 수 있는 언어를 함께 가집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Text/Localization/CultureInfo.h"
#include "Engine/Text/Localization/StringTable.h"

namespace sw
{
    class LocalizationProjectSet;

    /**
     * @class LocalizationLookup
     * @brief 언어 · 문화권 테이블을 바꾸는 함수가 거기서 정해지는 값을 스스로 다시 지어, 언어와 어긋난 사슬이나 표를 볼 수 없습니다.
     * @details 올린 글(`LocalizationProjectSet`)이 바뀌면 `rebuild` 를 부른다. 언어만 바뀌면 사슬만 다시 센다(실행 테이블은 문화권마다 이미 있다).
     *          잠금을 모른다. `LocalizationSubsystem` 이 `SW_GUARDED_BY` 로 들고 있어 고치는 메서드는 배타 잠금, const 메서드는 공유 잠금 아래에서만 부를 수 있다.
     */
    class SW_API LocalizationLookup
    {
    public:
        LocalizationLookup();
        LocalizationLookup( const LocalizationLookup& )            = delete;
        LocalizationLookup& operator=( const LocalizationLookup& ) = delete;

        /** @brief 올린 글 @p projects 로 실행 테이블과 조회 사슬을 다시 짓습니다. */
        void rebuild( const LocalizationProjectSet& projects );
        /** @brief 문화권 테이블을 바꾸고 @p projects 로 다시 짓습니다(의사 문화권의 표가 문화권 테이블을 따른다). */
        void setCultureTable( CultureTable cultureTable, const LocalizationProjectSet& projects );
        /** @brief 지금 언어(정규 코드)를 바꾸고 사슬을 다시 셉니다. */
        void setCurrentLanguage( string code );
        /** @brief 폴백 언어(정규 코드)를 바꾸고 사슬을 다시 셉니다. */
        void setFallbackLanguage( string code );

        const string&       getCurrentLanguage() const { return _currentLanguage; }
        const string&       getFallbackLanguage() const { return _fallbackLanguage; }
        const CultureTable& getCultureTable() const { return _cultureTable; }
        /** @brief 지금 문화권의 형식 데이터입니다. 포맷은 포인터만 복사해 잠금 밖에서 읽는다(ICU `Locale` 처럼 불변 공유). */
        const shared_ptr<const CultureInfo>& getCurrentCulture() const { return _currentCulture; }
        /** @brief 조회 순서입니다(지금 문화권과 부모, 폴백과 부모, 올린 프로젝트의 원문 문화권). */
        const vector<string>& getLookupCultures() const { return _listLookupCulture; }
        /** @brief 고를 수 있는 언어 코드입니다(사전 순). 쿠킹본은 사슬에 든 문화권만 읽어 두므로 프로젝트가 적은 쿠킹된 문화권도 든다. 배포에는 의사 문화권이 없습니다. */
        const vector<string>& getAvailableLanguages() const { return _listAvailableLanguage; }

        /** @brief 조회 사슬에서 키 해시의 글을 찾습니다. 빈 글은 건너뛰며, 어디에도 없으면 nullptr 입니다. */
        const utf8* findByHash( uint64 keyHash ) const;
        /** @brief 문화권(정규 코드, 빈 값이면 지금 문화권)의 폰트 대체 목록입니다. 적힌 것이 없으면 폴백 문화권의 것입니다. */
        vector<string> findFontFallback( string_view code ) const;

    private:
        /** @brief 조회 순서와 지금 문화권의 형식 데이터를 다시 셉니다. */
        void rebuildChain();
        /** @brief 그 코드의 실행 테이블입니다. 없으면 만듭니다. */
        StringTable& getOrCreateTable( const string& code );

    private:
        CultureTable                                   _cultureTable;
        string                                         _currentLanguage;
        string                                         _fallbackLanguage;
        LocalizedTextArena                             _textArena; ///< 테이블이 문자열을 두는 저장소 — 테이블보다 먼저 서고 나중에 사라진다
        unordered_map<string, unique_ptr<StringTable>> _mapLanguageTable;
        vector<string>                                 _listAvailableLanguage;
        vector<string>                                 _listSourceCulture; ///< 올린 프로젝트의 원문 문화권(올린 순서) — 사슬의 끝
        vector<string>                                 _listLookupCulture;
        shared_ptr<const CultureInfo>                  _currentCulture; ///< 사슬을 다시 셀 때만 새 스냅숏으로 바꾼다
    };
} // namespace sw
