/**
 * @file AssetRefBase.h
 * @brief 타입 있는 에셋 참조(`AssetRef<T>`)의 값 부분입니다 — 경로와 대상 종류를 품고, 스스로 읽지 않습니다.
 * @details 직렬화는 이 형식 하나만 안다. `AssetRef<T>` 는 칸을 더하지 않으므로 어떤 `T` 든 처리기 "AssetRef" 하나가 읽고 쓴다(파서가 `TComponentHandle<T>` 를 `ComponentHandle`
 *          하나로 모으는 것과 같은 길이다). 대상 종류를 프로퍼티 메타가 아니라 값이 품는 까닭은 글 처리기가 값 주소만 받기 때문이다 — `vector<AssetRef<T>>` 의 원소, 중첩 구조체,
 *          덮어쓰기 패치, 인스펙터가 모두 같은 검사를 지난다.
 *          저장 꼴은 정체성이다 — `guid:<32자>`(`AssetIndex::makeReferenceText`). 경로는 옮기면 바뀌어 리다이렉트 줄이 영구히 쌓이므로, 파일에는 GUID 를 적고 읽을 때
 *          런타임 색인(`AssetIndex`)으로 지금 경로를 푼다(유니티 직렬화 참조의 guid, Godot 4 `uid://` 와 같다. 언리얼 `FSoftObjectPath` 의 경로 + 리다이렉터를 버린 자리다).
 *          값은 경로와 GUID 를 함께 든다 — 경로를 받는 쓰는 쪽(`path` · `string_view`)은 그대로이고, 쓰기는 GUID 가 있으면 GUID 를 적는다.
 *          읽기는 경로 글도 받아 색인으로 GUID 를 찾아 둔다(코드의 대입 · 사람이 적은 값 · 시나리오 — Godot 의 ext_resource 도 path 와 uid 를 다 읽는다). 다시 저장하면 GUID 로 바뀐다.
 *          GUID 가 없는 값(내장 이름 `Cube`, 색인에 없는 경로)은 글 그대로 쓴다. 층이 직렬화라 캐시를 모른다. 캐시로 가는 길은 `Engine/Data/Asset/AssetRef.h` 가 잇는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

namespace sw
{
    class SerializeContext;
    struct AssetReferenceTarget;

    /**
     * @class AssetRefBase
     * @brief 경로(에셋 id)와 대상 종류입니다. 직접 만들지 않고 `AssetRef<T>` 로 씁니다.
     */
    class SW_API AssetRefBase
    {
    public:
        /** @brief 리플렉션 형식 이름입니다. 파서가 `AssetRef<T>` 칸의 형식을 이 이름으로 적는다(`PropertyResolver`). */
        static constexpr const utf8* kTypeName = "AssetRef";

        /** @brief 참조가 비었으면 true 입니다. 빈 참조는 "가리키지 않음" 이고 종류 검사를 하지 않는다. */
        [[nodiscard]] bool empty() const { return _path.empty(); }
        /** @brief 경로 글입니다. */
        [[nodiscard]] const string& path() const { return _path; }
        /** @brief 경로 글(끝에 0)입니다. */
        [[nodiscard]] const utf8* c_str() const { return _path.c_str(); }
        /**
         * @brief 경로의 intern 열쇠입니다(빈 참조면 빈 열쇠). 넣을 때(`assign`) 한 번 만들어 둔다 — 프레임마다 경로를 쓰는 곳(빛 쿠키 · 이미지 위젯)이
         *        글에서 다시 intern 하지 않게 한다(FNV · 샤드 잠금). 표시 철자는 경로 그대로다.
         */
        [[nodiscard]] const hashed_string& getKey() const { return _key; }
        /** @brief 에셋 입구(`AssetIO`)에 넘길 id 입니다. */
        [[nodiscard]] AssetID getAssetID() const { return AssetID{ _path }; }
        /** @brief 경로를 받는 함수(`string_view`)에 그대로 넘깁니다. 이 값은 이미 경로라 짐작하는 변환이 아니다. */
        operator string_view() const noexcept { return _path; } // NOLINT(misc-explicit-constructor)
        /** @brief 대상 종류입니다. */
        [[nodiscard]] const AssetTypeDesc& getTargetType() const { return *_pTargetType; }
        /** @brief 대상의 정체성입니다. 빈 참조 · 내장 이름 · 색인에 없는 경로면 없음입니다. */
        [[nodiscard]] const optional<AssetGUID>& getGUID() const { return _guid; }
        /** @brief 저장 글입니다 — GUID 가 있으면 `guid:<32자>`, 없으면(내장 이름 · 색인에 없는 경로 · 빈 참조) 경로 글 그대로. */
        [[nodiscard]] string toText() const;
        /** @brief @p other 와 `toText` 가 같은지입니다(글을 만들지 않는다). GUID 가 있으면 GUID 가, 둘 다 없으면 경로가 정한다. */
        [[nodiscard]] bool hasSameText( const AssetRefBase& other ) const
        {
            if ( _guid.has_value() != other._guid.has_value() )
                return false;
            return _guid.has_value() ? *_guid == *other._guid : _path == other._path;
        }

        [[nodiscard]] bool operator==( string_view other ) const { return string_view( _path ) == other; }
        [[nodiscard]] bool operator!=( string_view other ) const { return string_view( _path ) != other; }
        [[nodiscard]] bool operator==( const AssetRefBase& other ) const { return _path == other._path; }
        [[nodiscard]] bool operator!=( const AssetRefBase& other ) const { return _path != other._path; }

        /**
         * @brief 참조 글을 넣습니다 — GUID 참조(`guid:<32자>`)는 런타임 색인(`AssetIndex::resolve`)으로 경로를 풀고, 경로 글은 색인에서 GUID 를 찾아 둔다(없으면 GUID 없이 경로만).
         * @details 앞뒤 공백은 뺀다. 빈 글은 칸을 비운다 — 쓰는 쪽의 `.empty()` 분기가 그대로 동작하도록 오류가 아니다(필수 칸은 `PROPERTY( Required )` 가 본다).
         *          GUID 글이 틀렸거나(`AssetRef.InvalidGUID`) 색인에 없거나(`AssetRef.UnknownGUID` — 지운 에셋 · 색인을 아직 걸지 않았다) 풀린 경로가 대상 종류의 것이
         *          아니면(`AssetRef.WrongType`) 오류를 남기고 false 이며 값은 그대로다(다른 에셋으로 대신하지 않는다).
         */
        [[nodiscard]] bool assign( string_view text );
        /** @brief 참조를 비웁니다. */
        void clear()
        {
            _path.clear();
            _key  = hashed_string{};
            _guid = nullopt;
        }

        /**
         * @brief @p path 가 종류 @p type 의 에셋이면 true 입니다 — 내장 이름(철자 그대로), 실행 중 자원의 경로 규칙(렌더 텍스처), 합 종류의 구성 종류, 접미사(대소문자 무시), 접미사가 없는 카탈로그는 경로 규칙(`AssetTypeDesc::PathRule`) 순으로 본다.
         * @details 모두 없는 종류는 경로로 가를 수 없어 어떤 경로도 받지 않는다(`AssetRef<T>` 는 그런 대상을 컴파일에서 막는다 — `AssetTypeDesc::canIdentifyPath`).
         */
        [[nodiscard]] static bool isPathOfTarget( string_view path, const AssetTypeDesc& type );
        /**
         * @brief 참조 글 @p text 를 풀고(`AssetIndex::readReferenceText`) 종류 @p type 의 것인지 봅니다. 빈 글은 종류를 보지 않습니다.
         * @return 틀린 GUID 글이면 `InvalidArgument`, 색인에 없으면 `NotFound`, 다른 종류면 `Unsupported`(대상은 풀린 경로)입니다.
         */
        [[nodiscard]] static expected<AssetReferenceTarget> readTarget( string_view text, const AssetTypeDesc& type );
        /** @brief 값이 대상 종류의 내장 에셋 이름(`Cube`)이나 실행 중 자원의 경로(`rendertarget/…`)면 true 입니다. 파일이 아니므로 캐시 · 쿠킹 · 참조 검사가 파일로 찾지 않는다. */
        [[nodiscard]] bool isBuiltin() const;

        /** @brief 상태 코덱입니다(`StateIO::findStateValue` — 상태 칸 · 상태 구조체 안의 참조). 글 처리기와 같은 저장 글을 싣고, 풀 수 없거나 종류가 다른 글이면 읽기를 거절한다(`StateIO::textValue`). */
        template <typename TStateIO>
        void serializeState( TStateIO& io )
        {
            io.textValue( *this );
        }

    protected:
        explicit AssetRefBase( const AssetTypeDesc& targetType )
            : _path{}
            , _key{}
            , _guid{}
            , _pTargetType{ &targetType }
        {
        }

    private:
        string               _path;
        hashed_string        _key;         ///< `_path` 의 intern 열쇠(`getKey`). `_path` 를 바꾸는 곳(`assign` · `clear`)이 함께 바꾼다
        optional<AssetGUID>  _guid;        ///< 대상의 정체성(저장 꼴). `_path` 를 바꾸는 곳이 함께 바꾼다
        const AssetTypeDesc* _pTargetType; ///< `T::kAssetType` 의 주소다. 이 값을 가진 코드의 이미지에 있으므로 값보다 오래 산다
    };
} // namespace sw
