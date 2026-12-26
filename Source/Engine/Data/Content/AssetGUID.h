/**
 * @file AssetGUID.h
 * @brief 에셋의 정체성(무작위 128비트 GUID)과 그 글 표기 규칙입니다.
 * @details 경로는 옮기면 바뀐다 — 경로를 id 로 쓰면 옮길 때마다 리다이렉트 줄이 영구히 쌓인다. GUID 는 에셋이 처음 생길 때 한 번 만들고
 *          내용이 바뀌어도 · 옮겨도 그대로다. 내용이 바뀌었는지는 따로 내용 해시(`ContentHash`)가 말한다. 유니티 `.meta` 의 guid, Godot 4 의 `uid://` 와 같은 자리다.
 *          - 빈 값이 없다. 기본 생성자가 없고 만드는 길은 `create`(새 정체성) · `tryParse`(적힌 정체성) · `fromName`(이름에서 만든 결정적 정체성: 임포트 산출물 · 내용 주소 파일) 셋뿐이다 — 없음은 `optional<AssetGUID>` 로 적는다.
 *          - 글 표기는 하나다. 소문자 16진 32 자(하이픈 없음, 유니티 표기). 대문자 · 하이픈 · 모두 0 은 받지 않는다 — 같은 GUID 를 두 철자로 적으면 글로 대조하는 린트 · 색인이 갈린다.
 *          - 자리. 모든 에셋이 곁의 `<파일>.meta` 서술(`AssetMeta`)에 둔다(유니티와 같다). 글 안에 두지 않는 까닭: 데이터 상속(`_base` 합치기)이 부모의 칸을 자식에게 베껴
 *            두 에셋이 한 정체성을 갖게 되고, 확장자마다 자리가 달라진다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Hash/ID128.h"

namespace sw
{
    /**
     * @class AssetGUID
     * @brief 에셋 하나의 정체성입니다. 값은 `GUID`(128 비트) 하나이고, 이 형식은 빈 값 금지와 이름 기반 정체성만 더한다. 파일 머리말 참고.
     */
    class SW_API AssetGUID
    {
    public:
        /** @brief 글 표기의 길이(소문자 16진 32 자)입니다. */
        static constexpr size_t kTextLength = GUID::kTextLength;

        /** @brief 새 정체성을 만듭니다(`GUID::create` — 운영체제 난수 128 비트). 손으로 만든 에셋의 정체성을 만드는 길은 이것 하나다. */
        [[nodiscard]] static AssetGUID create() { return AssetGUID{ GUID::create() }; }
        /**
         * @brief 이름 @p name 에서 결정적으로 만든 정체성입니다(UUID v5 처럼 이름 기반 — 같은 이름은 늘 같은 GUID). 대소문자는 가리지 않는다(에셋 id 색인과 같다).
         * @details 모델 임포트가 꺼낸 이미지(원본 트리의 `textures/<모델>/` — 두 사람이 따로 임포트해도 같은 GUID 여야 한다)만 쓴다. 이 값인지로 꺼낸 이미지와 손 텍스처를 가른다(`AssetImportPipeline::isExtractedSource`). 손으로 만든 에셋은 `create` 다(이름을 바꿔도 정체성이 그대로여야 한다).
         */
        [[nodiscard]] static AssetGUID fromName( string_view name );
        /**
         * @brief 정체성 @p nameSpace 안의 이름 @p name 에서 결정적으로 만든 정체성입니다(UUID v5 의 이름공간 + 이름).
         * @details 임포트 산출물 표(`AssetMeta::_listOutput`)에 처음 드는 이름의 GUID 다 — 원본 GUID 와 산출물 이름(`.mesh` · `/materials/mi_eyes.material`)에서 나오므로 다른 컴퓨터에서 처음 임포트해도 같다.
         *          그 뒤로는 표의 줄이 정체성이다(유니티 `.meta` 의 하위 에셋 표 — 이름에서 만든 fileID 를 표에 적는다). 파이썬 도구(`asset_guid.py` 의 `make_output_guid`)가 같은 규칙이다.
         */
        [[nodiscard]] static AssetGUID fromName( const AssetGUID& nameSpace, string_view name );
        /** @brief 글 표기 @p text 를 읽습니다(`GUID::tryParse`). 소문자 16진 32 자가 아니거나 모두 0 이면 없음입니다(대소문자 · 하이픈을 고쳐 읽지 않는다). */
        [[nodiscard]] static optional<AssetGUID> tryParse( string_view text );
        /** @brief 128 비트 값 @p guid 를 읽습니다(와이어에서 받은 두 반쪽). 모두 0 이면 없음입니다. */
        [[nodiscard]] static optional<AssetGUID> tryFromGUID( const GUID& guid )
        {
            if ( guid.isValid() == false )
                return nullopt;
            return AssetGUID{ guid };
        }

        /** @brief 128 비트 값입니다. 와이어는 두 반쪽(`getHigh` · `getLow`)으로 싣는다. */
        [[nodiscard]] const GUID& getGUID() const { return _guid; }
        /** @brief 글 표기(소문자 16진 32 자)입니다. */
        [[nodiscard]] string toString() const { return _guid.toString(); }
        /** @brief 해시 키(`DefaultHash`)입니다. */
        [[nodiscard]] uint64 computeHash() const { return _guid.computeHash(); }

        [[nodiscard]] bool operator==( const AssetGUID& other ) const { return _guid == other._guid; }
        [[nodiscard]] bool operator!=( const AssetGUID& other ) const { return _guid != other._guid; }
        /** @brief 정렬 순서(`GUID` 의 순서)입니다 — 색인을 늘 같은 순서로 쓴다. */
        [[nodiscard]] bool operator<( const AssetGUID& other ) const { return _guid < other._guid; }

    private:
        /** @brief @p guid 는 모두 0 이 아니다(부르는 쪽이 지킨다). */
        explicit AssetGUID( const GUID& guid )
            : _guid{ guid }
        {
        }
        /** @brief 이름 해시 두 개(섞기 전)로 만든 정체성입니다 — 모두 0(글 표기가 받지 않는다)은 정해진 값으로 비켜 결정성을 지킨다. */
        static AssetGUID fromNameHash( uint64 highHash, uint64 lowHash );

    private:
        GUID _guid;
    };
} // namespace sw
