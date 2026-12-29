/**
 * @file ModelImportJSON.h
 * @brief 모델 원본(glTF · VRM 확장)의 JSON 객체를 리플렉션 구조체로 읽는 창구입니다(`VrmAvatarDef` · `ToonMaterialDef`).
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"

#include <initializer_list>

namespace sw::editor
{
    /**
     * @struct ModelImportJSON
     * @brief 바깥 문서의 객체 하나를 `JSONFields::overlayExternal` 로 읽고 모르는 키를 임포트 무시 목록에 모읍니다.
     */
    struct ModelImportJSON
    {
        /** @brief glTF 의 모든 객체에 올 수 있는 공통 키입니다. 무시 목록에 올리지 않는다. */
        static constexpr string_view kArrCommonKey[] = { "extensions", "extras" };

        /** @brief 지원하지 않는 값의 경로 @p path 를 무시 목록 @p pOutListIgnored(nullptr 이면 모으지 않는다)에 한 번만 넣습니다. */
        static void addIgnored( vector<string>* pOutListIgnored, string_view path )
        {
            if ( pOutListIgnored != nullptr )
                VectorUtil::addUnique( *pOutListIgnored, string{ path } );
        }

        /**
         * @brief 객체 @p object 를 리플렉션 구조체 @p inoutParams 에 겹쳐 읽습니다. 적지 않은 칸은 지금 값(부르는 쪽이 넣은 명세 기본값)입니다.
         * @details 모르는 키는 `<source>.<키>` 로 @p pOutListIgnored 에 한 번씩 간다(공통 키 `kArrCommonKey` 는 빼고). 객체가 없거나 null 이면 읽지 않는다.
         *          틀린 값은 `JSONFields` 가 키 이름과 함께 로그에 남기고, 돌려주는 오류의 대상은 @p context(어느 원소인지)다. @p listOwnerReadKey 는 부르는 쪽이 읽거나 옮기지 않는 키다.
         */
        template <typename TParams>
        [[nodiscard]] static expected<void> overlayExternal( const JSONValue& object, string_view source, string_view context, TParams& inoutParams, vector<string>* pOutListIgnored,
                                                             std::initializer_list<string_view> listOwnerReadKey = {} )
        {
            if ( object.isValid() == false || object.isNull() )
                return {};
            vector<string> listIgnoredKey;
            const bool     bRead = JSONFields::overlayExternal( object, inoutParams, source, listIgnoredKey, listOwnerReadKey );
            for ( const string& ignoredKey : listIgnoredKey )
            {
                const string_view key = string_view( ignoredKey ).substr( source.size() + 1 ); // `<source>.` 뒤
                if ( VectorUtil::contains( kArrCommonKey, key ) == false )
                    addIgnored( pOutListIgnored, ignoredKey );
            }
            if ( bRead == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "a value cannot be read (the log names the key)", context } );
            return {};
        }
    };
} // namespace sw::editor
