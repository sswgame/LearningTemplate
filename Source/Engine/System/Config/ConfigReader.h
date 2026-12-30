/**
 * @file ConfigReader.h
 * @brief 설정 글(JSON · XML)을 리플렉션 형식에 엄격하게 읽는 함수입니다. 상태가 없다 — 읽은 값은 부르는 쪽이 가진다.
 * @details 에디터 · 셰이더 · 게임 모듈 · 서버가 모두 이것으로 읽는다. 엔진이 소유하는 호스트 설정 둘(`EngineConfig` · `GameConfig`)과 그 다시 읽기는 `ConfigSubsystem` 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"

#include "Foundation/Reflection/ReflectionFwd.h"

#include <type_traits>
#include <utility>

namespace sw
{
    class ValidationContext;
    class XMLNode;

    template <typename T>
    class ConfigFileID;

    /**
     * @struct ConfigReader
     * @brief 설정 파일 · 글 · XML 요소를 읽는 규칙 한 곳입니다(모르는 키 · 빠진 필수 칸 · 범위 밖 값 · 형식의 `validate` 가 모두 오류다).
     */
    struct SW_API ConfigReader
    {
        /** @brief 설정 형식이 칸 사이의 규칙을 스스로 검사하는지입니다(`void validate( ValidationContext& ) const`). 칸 하나의 범위는 `PROPERTY( Min/Max )` 다. */
        template <typename T, typename = void>
        struct HasValidate : std::false_type
        {
        };
        template <typename T>
        struct HasValidate<T, std::void_t<decltype( std::declval<const T&>().validate( std::declval<ValidationContext&>() ) )>> : std::true_type
        {
        };

        /**
         * @brief 설정 하나를 파일에서 읽어 @p outConfig 에 담습니다.
         * @details 경로는 부르는 쪽이 경계에서 한 번 푼다. 프로젝트 루트 상대 글은 `resolveConfigPath` 를 거치고, 이미 절대인 경로는 그대로 넘긴다.
         * @return 없으면 `Missing`(로그 없음), 틀렸으면 `Invalid`(키 이름과 함께 오류를 남겼다)
         * @note 없는 파일은 정상 상태라 `readOptionalTextFile` 한 번으로 읽는다(있는지 묻고 읽지 않는다 - R7).
         */
        template <typename T>
        [[nodiscard]] static ReadResult readConfigFile( T& outConfig, const DiskPath& path )
        {
            string           jsonString;
            const ReadResult read = readConfigText( path, jsonString );
            if ( read != ReadResult::Read )
                return read; // 없으면 Missing, 틀리면 Invalid(이유는 읽기 · 바탕 합치기가 오류로 남겼다)
            if ( readConfigJSON( outConfig, jsonString, path.c_str() ) == false )
                return ReadResult::Invalid;
            SW_LOG_INFO_ID( "ConfigReader.ConfigLoadedSuccessfully", "Config loaded successfully from %#", path.c_str() );
            return ReadResult::Read;
        }

        /**
         * @brief 설정 파일 하나의 글을 읽고, 맨 위에 `_base` 가 있으면 바탕 사슬 위에 덮은 글을 @p outJSON 에 씁니다(규칙은 `PlatformConfigOverride::applyBaseFile` 한 곳).
         * @details 디스크에서 설정을 읽는 길(`readConfigFile` · `readConfig` · 호스트 설정의 `ConfigSource`)은 모두 이 함수를 지난다. 한쪽만 바탕을 합치면 같은 파일이 읽는 길에 따라 다른 값이 된다.
         * @return 없으면 `Missing`(로그 없음), 읽지 못했거나 바탕을 합치지 못하면 `Invalid`(오류를 남겼다)
         */
        [[nodiscard]] static ReadResult readConfigText( const DiskPath& path, string& outJSON );

        /**
         * @brief 설정 파일의 경로입니다. 절대 경로면 그대로, 상대 경로면 프로젝트 루트(`ProcessRoots::_project`) 아래다 - 한 곳이다.
         * @details 작업 폴더 · 실행 파일 폴더는 찾지 않는다(띄운 자리에 따라 다른 설정 파일을 읽게 된다). 있는지는 묻지 않는다 - 읽기가 답한다.
         */
        [[nodiscard]] static AbsolutePath resolveConfigPath( string_view filePath );

        /**
         * @brief 자리가 정해진 설정(`ConfigFileID` — 파일 하나 또는 파일 안의 섹션 하나)을 읽습니다. 자리가 곧 형식이라 모르는 키 · 빠진 필수 칸 · 범위 밖 값 · 형식의 규칙(`validate`)이 모두 오류입니다(`parseConfig`).
         * @return 파일이나 섹션이 없으면 `NotFound`(로그 없음 — 없어도 되는 설정은 부르는 쪽이 가른다), 틀렸으면 `InvalidArgument`(칸 이름은 로그에 남았다)입니다. 대상 글은 `경로` 또는 `경로:섹션` 이다.
         */
        template <typename T>
        [[nodiscard]] static expected<T> readConfig( const ConfigFileID<T>& file )
        {
            const expected<string> text = readSectionText( file.getPath(), file.getSection() );
            if ( text.has_value() == false )
                return unexpected( text.error() );
            const string label = makeSourceLabel( file.getPath(), file.getSection() );
            return parseConfig<T>( *text, label.c_str() );
        }
        /** @brief 설정 자리의 표시 글입니다 — 섹션이 없으면 @p pPath, 있으면 `경로:섹션`(`readConfig` 의 오류 대상 · 로그 출처). */
        [[nodiscard]] static string makeSourceLabel( const utf8* pPath, const utf8* pSection );
        /** @brief `readConfig` 의 글 판입니다(구운 섹션 · 테스트). */
        template <typename T>
        [[nodiscard]] static expected<T> parseConfig( string_view jsonString, const utf8* pSourceLabel )
        {
            T config{};
            // 형식의 검사는 로그 대신 오류 값으로 돌려준다 — 형식 지정 `readConfigJSON` 은 검사 결과를 로그로 낸다.
            if ( readConfigJSON( &config, *T::StaticType(), jsonString, pSourceLabel ) == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "the config has an unknown key, a missing key or a bad value (the log names it)", pSourceLabel } );
            if constexpr ( HasValidate<T>::value )
            {
                const expected<void> valid = validateConfig( &config, &ConfigReader::callValidate<T>, pSourceLabel );
                if ( valid.has_value() == false )
                    return unexpected( valid.error() );
            }
            return config;
        }

        /**
         * @brief 설정 JSON 하나를 @p pInstance 에 엄격하게 읽습니다.
         * @details 모르는 키, 대소문자만 다른 키, 읽지 못한 값, 빠진 필수 칸(`PROPERTY( Required )` — 구조체 칸 · 구조체 목록 원소 안까지), `PROPERTY( Min/Max )` 밖 숫자를 모두 키 이름과 @p pSourceLabel 로 오류 로그에 남기고
         *          false 를 반환한다(첫 오류에서 멈추지 않는다. 한 번에 다 고치게 하려는 것이다). 설정이 아닌 리플렉션 타입(`EditorToolDefaults`)도 이 함수로 읽는다.
         *          구조체 필드 안의 모르는 키는 바깥 필드 이름과 본문으로 표시된다.
         */
        [[nodiscard]] static bool readConfigJSON( void* pInstance, const TypeInfo& typeInfo, string_view jsonString, const utf8* pSourceLabel );
        /**
         * @brief 설정 XML 요소 하나(`<Engine _windowTitle="…"/>` — 속성과 자식이 칸)를 @p pInstance 에 엄격하게 읽습니다.
         * @details 모르는 속성 · 자식, 읽지 못한 값, 빠진 필수 칸(`PROPERTY( Required )`, 맨 위 칸만), 범위 밖 숫자를 모두 오류 로그에 남기고 false 를 반환한다.
         *          요소의 이름은 보지 않는다 — 부르는 쪽이 이름으로 찾은 요소다. 한 파일 안의 요소 하나를 소유하는 설정(`PackEngineSettings`)과 프로젝트 설정 창이 같은 규칙으로 읽는다.
         */
        [[nodiscard]] static bool readConfigXMLElement( void* pInstance, const TypeInfo& typeInfo, const XMLNode& element, const utf8* pSourceLabel );
        /**
         * @brief 루트가 타입 이름인 설정 XML 문서를 `readConfigXMLElement` 규칙으로 읽습니다.
         * @details 파일이 곧 그 타입 하나인 표(`Skeleton`, `MeshLODSettings` …)의 길이다. 루트 이름이 다르면 다른 종류의 파일이다 — `Xml.WrongRoot` 로 멈춘다.
         */
        [[nodiscard]] static bool readConfigXMLDocument( void* pInstance, const TypeInfo& typeInfo, string_view documentXML, const utf8* pSourceLabel );

        /**
         * @brief `readConfigJSON` 의 타입 지정 버전입니다. 형식이 칸 사이 규칙을 가지면(`HasValidate`) 읽은 뒤 그 검사도 돌려 결과를 로그로 냅니다.
         * @details 파일 읽기 · 구운 글 · 다시 읽기 · 층 합치기가 모두 이 길을 지나므로, 검사를 부르는 쪽마다 따로 적지 않는다(`EngineConfig::validate`).
         *          새 값에 읽고 검사까지 통과해야 @p outConfig 에 옮긴다(`StagedRead`). 틀린 칸에서 지면 @p outConfig 는 그대로다.
         */
        template <typename T>
        [[nodiscard]] static bool readConfigJSON( T& outConfig, string_view jsonString, const utf8* pSourceLabel )
        {
            return StagedRead::into( outConfig, [jsonString, pSourceLabel]( T& staged )
            {
                if ( readConfigJSON( &staged, *T::StaticType(), jsonString, pSourceLabel ) == false )
                    return false;
                if constexpr ( HasValidate<T>::value )
                    return reportConfigValidation( &staged, &ConfigReader::callValidate<T>, pSourceLabel );
                else
                    return true;
            } );
        }

        /**
         * @brief @p jsonString 의 키마다 두 인스턴스의 그 필드가 같은 JSON 으로 쓰이면 @p outListKey 에 담습니다(구조체 필드는 안으로 들어가 `_window._width` 처럼 표기).
         * @details 두 값은 같은 직렬화기로 다시 써서 비교하므로 숫자와 색 표기 차이는 같다고 본다. 읽지 못하는 JSON 이면 false 입니다.
         */
        [[nodiscard]] static bool collectEqualKeys( const void* pLeft, const void* pRight, const TypeInfo& typeInfo, string_view jsonString, vector<string>& outListKey );

    private:
        /** @brief 형식 없는 검사 함수 자리(`validateConfig` · `reportConfigValidation`)에 넘길 @p T 의 `validate` 입니다. */
        template <typename T>
        static void callValidate( const void* pConfig, ValidationContext& context )
        {
            static_cast<const T*>( pConfig )->validate( context );
        }

        /**
         * @brief 설정 파일 @p pPath(프로젝트 루트 기준)를 `_base` 사슬까지 합쳐 읽습니다(`readConfigText`). @p pSection 이 있으면 합친 글의 맨 위 키 값만 JSON 글로 돌려줍니다.
         * @return 파일 · 섹션이 없으면 `NotFound`(로그 없음), 읽거나 바탕을 합치지 못하면 `ExternalFailure`, JSON 이 아니거나 섹션이 객체가 아니면 `InvalidArgument` 입니다. 오류 대상은 @p pPath 다.
         */
        [[nodiscard]] static expected<string> readSectionText( const utf8* pPath, const utf8* pSection );
        /** @brief 설정 형식의 검사(@p pfnValidate)를 돌려 오류 값으로 돌려줍니다(`ValidationContext::toExpected`). 템플릿이 ValidationContext 정의를 끌어오지 않게 .cpp 에 둔다. */
        [[nodiscard]] static expected<void> validateConfig( const void* pConfig, void ( *pfnValidate )( const void*, ValidationContext& ), const utf8* pSourceLabel );
        /** @brief 설정 형식의 검사(@p pfnValidate)를 돌려 결과를 로그로 냅니다(`ValidationContext::report`). 오류가 없으면 true 입니다. */
        [[nodiscard]] static bool reportConfigValidation( const void* pConfig, void ( *pfnValidate )( const void*, ValidationContext& ), const utf8* pSourceLabel );
    };
} // namespace sw
