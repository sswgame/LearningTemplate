/**
 * @file OnlineProviderFile.h
 * @brief 온라인 서버 키트의 외부 제공자 설정 파일(`{ "providers": [ { … }, … ] }`)을 읽는 한 곳입니다.
 * @details 계정(외부 로그인) · 경제(영수증) · 라이브 운영(푸시) 키트가 같은 모양의 파일을 저마다 읽었다(파일 읽기 · JSON · `providers` 배열 · 항목이 객체인지 · 신뢰 PEM 짝 검사가 세 벌).
 *          이제 그 틀은 여기 하나이고 키트는 항목 하나를 읽는 함수만 준다. 경로는 키트 설정 읽기(`OnlineServerKitEntry::resolveFile`)가 이미 풀었다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/JSON/RawJSONText.h"
#include "Engine/Data/Serialization/XML/NamedText.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 제공자 항목의 `type` 아닌 키 하나입니다. 값의 형식은 종류의 구조체가 알므로 원문으로 받는다. */
    REFLECT()
    struct OnlineProviderSetting
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY( Required )
        RawJSONText _value{};
    };

    /** @brief 제공자 파일의 항목 하나입니다. 키트는 `_type` 로 종류의 반사 구조체를 골라 나머지 키를 `readSettings` 로 읽는다. */
    REFLECT()
    struct OnlineProviderEntry
    {
        REFLECT_BODY();

        /** @brief 종류 이름입니다. 빠졌으면 빈 글이고 키트가 모르는 종류로 거절한다(받는 종류의 목록을 키트가 안다). */
        PROPERTY()
        string _type{};
        PROPERTY()
        ExtraAttributeList<OnlineProviderSetting> _listSetting{};

        /** @brief 나머지 키를 종류의 구조체 @p TSettings 로 읽습니다. 모르는 키 · 빠진 필수 키 · 읽지 못한 값은 키 이름이 로그에 남고 오류입니다. */
        template <typename TSettings>
        [[nodiscard]] PropertyReadResult<TSettings> readSettings( string_view sourceName ) const
        {
            return JSONFields::readNamedValues<TSettings>( _listSetting, sourceName );
        }
    };

    /**
     * @struct OnlineProviderFile
     * @brief 제공자 설정 파일 한 쌍(제공자 JSON · 신뢰 PEM)을 읽습니다.
     */
    struct SW_ONLINE_CORE_SERVER_API OnlineProviderFile
    {
        /** @brief 항목 하나를 읽습니다. 틀리면 그 이유입니다. */
        template <typename Config>
        using EntryReader = expected<void> ( * )( const OnlineProviderEntry& entry, Config& outConfig );

        /**
         * @brief 제공자 파일 @p providersFile 의 항목을 모두 @p readEntry 로 읽어 @p outListConfig 에 담습니다.
         * @param pProvidersOption · pTrustOption 오류 글에 쓸 옵션 이름(`pushProvidersFile` · `pushTrustFile`)
         * @return 파일을 정하지 않았으면 빈 목록으로 성공이다(제공자 없음). 신뢰 PEM 만 정했거나, 파일을 못 읽거나, JSON · 항목이 틀리면 그 이유입니다.
         */
        template <typename Config>
        [[nodiscard]] static expected<void> read( const optional<AbsolutePath>& providersFile, const optional<AbsolutePath>& trustFile, const utf8* pProvidersOption,
                                                  const utf8* pTrustOption, EntryReader<Config> readEntry, vector<Config>& outListConfig )
        {
            outListConfig.clear();
            const expected<vector<OnlineProviderEntry>> listEntry = readEntries( providersFile, trustFile, pProvidersOption, pTrustOption );
            if ( listEntry.has_value() == false )
                return unexpected( listEntry.error() );
            for ( const OnlineProviderEntry& entry : *listEntry )
            {
                expected<void> read = readEntry( entry, outListConfig.emplace_back() );
                if ( read.has_value() == false )
                    return read;
            }
            return {};
        }

        /** @brief 항목 @p entry 에 `type` 말고 다른 키가 있으면 오류입니다. 개발 기능 DLL 이 올리는 제공자 종류(`fake`)는 키가 없어, 철자가 틀린 키가 조용히 무시되지 않게 한다. */
        [[nodiscard]] static expected<void> validateTypeOnly( const OnlineProviderEntry& entry );

        /** @brief 신뢰 PEM 옵션을 제공자의 TLS 등록이 받는 글로 바꿉니다. 정하지 않았으면 빈 글(그때 `https://` 제공자는 등록이 거절한다)입니다. */
        [[nodiscard]] static string_view getTrustText( const optional<AbsolutePath>& trustFile ) { return trustFile.has_value() ? string_view( trustFile->str() ) : string_view{}; }

    private:
        /** @brief 파일을 읽어 `providers` 배열의 항목을 돌려줍니다. 파일을 정하지 않았으면 빈 목록입니다. */
        [[nodiscard]] static expected<vector<OnlineProviderEntry>> readEntries( const optional<AbsolutePath>& providersFile, const optional<AbsolutePath>& trustFile,
                                                                                const utf8* pProvidersOption, const utf8* pTrustOption );
    };
} // namespace sw
