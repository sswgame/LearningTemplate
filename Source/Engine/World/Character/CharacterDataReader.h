/**
 * @file CharacterDataReader.h
 * @brief 캐릭터 데이터 XML(소켓, 레퍼런스 포즈, 체형, 피팅 테이블, 표면 채널)을 읽는 공통 도우미입니다. 모르는 이름은 모두 오류로 모읍니다.
 * @details 데이터를 사람이 직접 고치므로, 틀린 이름이 조용히 기본값이 되지 않게 한다. 모르는 속성이나 원소, 숫자가 아닌 값이 오류이고,
 *          읽기가 끝나면 로더가 오류를 한꺼번에 로그로 내고 실패를 반환한다. 오류는 `ValidationContext` 하나에 모은다(출처 이름은 그 문맥이 줄마다 붙인다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <initializer_list>
#include <type_traits>

namespace sw
{
    enum class XMLRootStatus : uint8;
    enum class Requirement : uint8;
    struct TypeInfo;

    struct float3;
    struct quaternion;

    class XMLDocument;
    class XMLNode;

    /**
     * @brief 손으로 읽는 데이터 파일 하나를 어디서 읽는지입니다. `CharacterDataReader::loadStaged` 가 받는다.
     * @details 만드는 쪽이 가진 id · 글을 가리키기만 하므로 부르는 식 안에서 만들어 넘긴다.
     */
    class CharacterDataSource
    {
        friend class CharacterDataReader;

    public:
        /** @brief 에셋 id 로 읽습니다(덮어쓰기 층 · 다시 읽기 기록을 받는다). */
        static CharacterDataSource fromAsset( const AssetID& assetID ) { return { assetID.view(), &assetID, {}, false }; }
        /** @brief 부르는 쪽이 이미 읽은 에셋 @p assetID 의 글을 읽습니다(펼치기 전 글의 `_base` 를 따로 보는 종류). */
        static CharacterDataSource fromAssetText( string_view text, const AssetID& assetID ) { return { assetID.view(), &assetID, text, true }; }
        /** @brief 떼어 낸 글을 읽습니다(테스트 · 에디터 미리 보기). @p sourceName 은 로그에 찍는 이름입니다. */
        static CharacterDataSource fromDetachedText( string_view text, string_view sourceName ) { return { sourceName, nullptr, text, true }; }

    private:
        /** @brief 네 칸의 짝이 맞아야 해서 팩터리만 만든다 */
        CharacterDataSource( string_view sourceName, const AssetID* pAssetID, string_view text, bool bHasText )
            : _sourceName{ sourceName }
            , _pAssetID{ pAssetID }
            , _text{ text }
            , _bHasText{ bHasText ? SW_TRUE : SW_FALSE }
        {
        }

    private:
        string_view    _sourceName;   ///< 로그에 찍는 이름
        const AssetID* _pAssetID;     ///< 에셋이면 그 id, 떼어 낸 글이면 nullptr
        string_view    _text;         ///< `_bHasText` 일 때 읽을 글
        uint8          _bHasText : 1; ///< 0 이면 에셋 파일을 읽는다
    };

    /**
     * @brief 파일 하나를 읽는 동안의 오류 모음과 필드 읽기 도우미입니다.
     * @details 손으로 읽는 필드는 `readAttribute` 하나이고 형식 · 문법 · 필수 여부는 `XMLReadUtil::readAttribute` 를 따른다. 오류는 이 읽개의 문맥(`getIssues`)에 쌓이고,
     *          하나라도 있으면 `finish` 가 실패해 로드가 멈춘다.
     */
    class SW_API CharacterDataReader
    {
    public:
        explicit CharacterDataReader( string_view sourceName );

        /**
         * @brief 데이터 파일 하나를 새 값에 읽고, 오류가 없을 때만 @p outTarget 으로 옮깁니다(`StagedRead`). 손으로 읽는 종류의 로드 입구는 모두 이 한 길을 지난다.
         * @details 문서를 열고 루트 @p pRootName 을 찾아 @p fnRead 를 부른 뒤 모인 오류를 한 번에 로그로 낸다. 실패하면 @p outTarget 은 부르기 전 값 그대로다.
         *          `ReflectedXMLFile::loadAsset`(언리얼 `UDataAsset` 로더)과 같은 자리이고, 종류는 원소를 읽는 몸통만 적는다.
         * @param fnRead `void( T& staged, const XMLNode& root, Extra..., CharacterDataReader& reader )` 이거나 `void ( T::* )( const XMLNode&, Extra..., CharacterDataReader& )` 입니다. 루트를 찾았을 때만 부른다.
         * @param extra 루트와 읽개 사이에 넘길 인자(처리기 등록부 · 본 배열 같은 읽기 문맥)입니다. 입구마다 같은 람다를 다시 적지 않게 한다.
         */
        template <typename T, typename TRead, typename... Extra>
        [[nodiscard]] static bool loadStaged( const CharacterDataSource& source, const utf8* pRootName, T& outTarget, const TRead& fnRead, const Extra&... extra )
        {
            return StagedRead::into( outTarget, [&]( T& staged )
            {
                const auto fnReadRoot = [&]( const XMLNode& root, CharacterDataReader& reader )
                {
                    if constexpr ( std::is_member_function_pointer_v<TRead> )
                        ( staged.*fnRead )( root, extra..., reader );
                    else
                        fnRead( staged, root, extra..., reader );
                };
                return readDocument( source, pRootName, &fnReadRoot, &CharacterDataReader::invokeRootRead<decltype( fnReadRoot )> );
            } );
        }

        /**
         * @brief 문서를 텍스트에서 파싱하고 루트 원소를 찾습니다. 실패하면 오류를 남기고 false 입니다.
         * @param pRootName 루트 원소 이름입니다(대소문자 무시).
         */
        [[nodiscard]] bool parseRoot( XMLDocument& outDocument, string_view xmlText, const utf8* pRootName, XMLNode& outRoot );

        /**
         * @brief 오류 하나를 남깁니다. 원소 이름을 앞에 붙입니다(`ValidationContext::addElementError`). id 없는 형태는 없다 — 오류 종류마다 id 를 정한다.
         * @param pID `"영역.사건"` 꼴의 글자 상수입니다(`SW_LOG_ERROR_ID` 와 같다). 테스트가 문구가 아니라 이것으로 찾는다.
         */
        void addError( const utf8* pID, const XMLNode& node, string_view message );
        /**
         * @brief 위의 서식 판입니다. 글을 @p format(`%#` 자리)과 인자로 만든다(`ValidationContext::addError` 와 같은 모양, 256 바이트에서 자른다).
         * @details 인자를 하나 이상 받아야 이 판이 골라진다. 이미 만든 글(`%` 가 든 글)은 위의 글 판으로 간다.
         */
        template <typename First, typename... Rest>
        void addError( const utf8* pID, const XMLNode& node, string_view format, First&& first, Rest&&... rest )
        {
            StringBuilder<constant::buffer::kMax256> message;
            message.appendFormat( format, std::forward<First>( first ), std::forward<Rest>( rest )... );
            addError( pID, node, message.view() );
        }
        /** @brief id 가 붙은, 원소와 상관없는 오류 하나를 남깁니다(@p pID 는 위와 같다). */
        void addError( const utf8* pID, string_view message );
        /** @brief 위의 서식 판입니다(`ValidationContext::addError` 에 그대로 넘긴다). */
        template <typename First, typename... Rest>
        void addError( const utf8* pID, string_view format, First&& first, Rest&&... rest )
        {
            _issues.addError( pID, format, std::forward<First>( first ), std::forward<Rest>( rest )... );
        }
        /**
         * @brief 원소 @p node 의 속성을 새 리플렉션 스키마 `TDef{}` 로 읽어 돌려줍니다(`XMLFields::readProperties<TDef>` — 모르는 이름 · 빠진 필수 · 범위 밖 값). 오류는 이 읽개의 목록에 쌓인다(`finish` 가 한꺼번에 낸다).
         * @details 칸 · 필수 · 범위 · 기본값은 스키마의 `PROPERTY` 가 정본이다 — 칸마다 `readAttribute` 를 부르고 속성 이름표를 따로 들지 않는다.
         */
        template <typename TDef>
        [[nodiscard]] PropertyReadResult<TDef> readProperties( const XMLNode& node )
        {
            PropertyReadResult<TDef> result{};
            const TDef               defaults{};
            result._bValid = readProperties( node, &result._value, &defaults, *TDef::StaticType() );
            return result;
        }
        /** @brief `readProperties` 와 같되 적지 않은 칸은 @p inoutDef 의 지금 값을 둡니다(`XMLFields::overlayProperties`, 부르는 쪽이 정한 기본값 위에 읽기). */
        template <typename TDef>
        bool overlayProperties( const XMLNode& node, TDef& inoutDef )
        {
            const TDef current = inoutDef; // 지금 값을 기본값으로 넘기면 적지 않은 칸이 그대로 남는다
            return readProperties( node, &inoutDef, &current, *TDef::StaticType() );
        }
        bool readProperties( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo );
        /** @brief 테이블에 없는 속성마다 오류를 남깁니다. */
        template <size_t Count>
        void reportUnknownAttributes( const XMLNode& node, const utf8* const ( &arrKnown )[Count] )
        {
            reportUnknownAttributes( node, arrKnown, Count );
        }
        /** @brief 속성이 하나라도 있으면 오류를 남깁니다(속성이 없어야 하는 원소, 예를 들어 루트). */
        void reportUnexpectedAttributes( const XMLNode& node ) { reportUnknownAttributes( node, nullptr, 0 ); }
        /** @brief 모르는 자식 원소 하나를 오류로 남깁니다. */
        void reportUnknownElement( const XMLNode& node );

        /**
         * @brief 속성 @p pName 을 @p T 로 읽어 @p inoutValue 에 넣습니다(`XMLReadUtil::readAttribute` 가 받는 형식). 오류는 이 읽개에 쌓이고 값은 그대로입니다.
         * @details 없을 때의 값을 인자로 받지 않는다. 기본값의 원본은 정의 구조체의 초기값 하나다(데이터 주도 계획 7.4).
         */
        template <typename T>
        void readAttribute( const XMLNode& node, const utf8* pName, Requirement requirement, T& inoutValue );

        /** @brief 오류를 모으는 문맥입니다. 검사 함수(`validateBones` 같은)가 여기에 바로 적는다. */
        ValidationContext& getIssues() { return _issues; }
        /** @brief 오류가 하나라도 있으면 true 입니다. */
        bool hasError() const { return _issues.hasError(); }
        /** @brief 오류가 있으면 한 줄씩 로그(Error)로 내고 false, 없으면 true 입니다. 로더가 끝에서 부릅니다. */
        [[nodiscard]] bool finish() const;

        /** @brief 실수 하나를 가장 짧은 표현으로 씁니다. */
        static string formatFloat( float32 value );
        /** @brief 세 수를 "x y z" 로 씁니다. */
        static string formatFloat3( const float3& value );
        /** @brief 회전을 도 단위 "피치 요 롤" 로 씁니다. */
        static string formatRotation( const quaternion& rotation );
        /** @brief 이름 목록을 공백으로 이어서 씁니다. */
        static string formatNameList( const vector<hashed_string>& listName );

    private:
        /** @brief `loadStaged` 의 몸통을 템플릿 밖에 두려고 읽기 함수를 지운 꼴입니다(`XMLDocument` 는 .cpp 에서만 본다). */
        using RootReadFunction = void ( * )( const void* pRead, const XMLNode& root, CharacterDataReader& reader );
        template <typename TReadRoot>
        static void invokeRootRead( const void* pRead, const XMLNode& root, CharacterDataReader& reader )
        {
            ( *static_cast<const TReadRoot*>( pRead ) )( root, reader );
        }
        /** @brief 문서를 열고 루트를 찾아 @p pfnRead 를 부른 뒤 `finish` 합니다. */
        [[nodiscard]] static bool readDocument( const CharacterDataSource& source, const utf8* pRootName, const void* pRead, RootReadFunction pfnRead );
        /** @brief @p source 를 열어 루트 원소를 찾습니다. 실패하면 이유를 오류로 남기고 false 입니다. */
        [[nodiscard]] bool openRoot( XMLDocument& outDocument, const CharacterDataSource& source, const utf8* pRootName, XMLNode& outRoot );
        void               reportUnknownAttributes( const XMLNode& node, const utf8* const* ppKnown, size_t knownCount );
        /** @brief 루트 찾기 결과가 실패면 이유를 오류로 남깁니다. 찾았으면 true 입니다. */
        bool reportRootStatus( const XMLDocument& document, XMLRootStatus status, const utf8* pRootName );

    private:
        ValidationContext _issues; ///< 모은 오류. 출처 이름(읽는 파일)을 들고 `report` 가 줄마다 붙인다
    };

    // `readAttribute` 가 받는 형식이다(CharacterDataReader.cpp 가 인스턴스화한다).
    extern template SW_API_EXTERN_TEMPLATE void CharacterDataReader::readAttribute<int32>( const XMLNode&, const utf8*, Requirement, int32& );
    extern template SW_API_EXTERN_TEMPLATE void CharacterDataReader::readAttribute<float32>( const XMLNode&, const utf8*, Requirement, float32& );
    extern template SW_API_EXTERN_TEMPLATE void CharacterDataReader::readAttribute<bool>( const XMLNode&, const utf8*, Requirement, bool& );
    extern template SW_API_EXTERN_TEMPLATE void CharacterDataReader::readAttribute<float3>( const XMLNode&, const utf8*, Requirement, float3& );
    extern template SW_API_EXTERN_TEMPLATE void CharacterDataReader::readAttribute<quaternion>( const XMLNode&, const utf8*, Requirement, quaternion& );
    extern template SW_API_EXTERN_TEMPLATE void CharacterDataReader::readAttribute<hashed_string>( const XMLNode&, const utf8*, Requirement, hashed_string& );
    extern template SW_API_EXTERN_TEMPLATE void CharacterDataReader::readAttribute<vector<hashed_string>>( const XMLNode&, const utf8*, Requirement, vector<hashed_string>& );
} // namespace sw
