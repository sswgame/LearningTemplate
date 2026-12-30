/**
 * @file AssetMeta.h
 * @brief 원본 곁의 서술 `<파일>.meta` 한 장(`AssetMeta`)과 그 줄 형식입니다. 어떤 파일이 서술을 갖는지는 `AssetIdentityRules` 가 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Content/AssetGUID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct AssetImportOverride
     * @brief 에셋 한 개의 임포트 예외 한 칸입니다 — 폴더 규칙(기본값)과 다른 값만 적는다(유니티 `.meta` 임포터 블록 · Godot `.import` `[params]` 의 자리).
     * @details Engine 은 임포터 설정 형식(Editor)을 모르므로 글 쌍이다. 칸 이름 · 값의 검증은 임포터가 규칙 사슬을 푼 뒤 마지막 층으로 같은 파서에 넣어 한다.
     */
    REFLECT()
    struct SW_API AssetImportOverride
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        string _key; ///< 규칙 파일과 같은 칸 이름("animationCodec" · "generateMips")
        PROPERTY( Required )
        string _value; ///< 그 칸의 값 글(규칙 파일 JSON 값의 글 표기)
    };

    /**
     * @struct AssetSourceAddress
     * @brief 서술이 적는 원본의 자리(`AssetMeta::_source`)입니다 — 곁의 파일 이름 `x.glb`, 또는 원본을 저장소 밖에 둔 내용 주소 `store:<SHA-256>/x.glb`. 다른 꼴은 없다.
     * @details 이름은 늘 서술의 짝(서술 이름에서 `.meta` 를 뗀 것)이다 — 임포트 규칙 · 결과 자리 · 종류가 이름에서 나오고 내용만 주소로 찾는다(언리얼 Virtual Assets). SHA-256 인 까닭은
     *          Git LFS 의 oid 와 같은 값이라 저장소를 새로 만들지 않고 옮길 수 있어서다. 내용을 여는 곳은 에디터의 `AssetSourceLocator` 하나다.
     */
    struct SW_API AssetSourceAddress
    {
        /** @brief 내용 주소 꼴의 머리입니다. */
        static constexpr string_view kStoreScheme = "store:";
        /** @brief SHA-256 글(소문자 16진)의 길이입니다. */
        static constexpr size_t kContentHashLength = 64;

        string _name;        ///< 원본 파일 이름
        string _contentHash; ///< 내용의 SHA-256(소문자 16진). 비면 곁의 파일이다

        /** @brief @p text 를 읽습니다. 두 꼴이 아니면(폴더가 든 이름 · 다른 머리 · 대문자 16진) 없음입니다. */
        [[nodiscard]] static optional<AssetSourceAddress> tryParse( string_view text );
        /** @brief 서술에 적는 글입니다. */
        string toText() const;
        /** @brief 원본이 저장소 밖(내용 주소)에 있습니까. */
        bool isStoredExternally() const { return _contentHash.empty() == false; }
    };

    /**
     * @struct AssetImportOutput
     * @brief 원본 `.meta` 의 산출물 표 한 줄입니다 — 원본 안의 산출물 이름(`AssetIdentityRules::ImportedSource::_outputName` — `.mesh` · `/materials/mi_eyes.material`)과 그 GUID.
     */
    REFLECT()
    struct SW_API AssetImportOutput
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        string _name;
        PROPERTY( Required )
        string _guid; ///< `AssetGUID` 글 표기

        [[nodiscard]] bool operator==( const AssetImportOutput& other ) const { return _name == other._name && _guid == other._guid; }
    };

    /**
     * @struct AssetMaterialRemap
     * @brief 원본 `.meta` 의 머티리얼 리맵 한 줄입니다 — 모델 안 머티리얼 슬롯 이름과, 그 슬롯에 대신 쓸 손 머티리얼의 GUID 참조(`guid:<32자>`).
     * @details 유니티 ModelImporter 의 `externalObjects`(Extract Materials 뒤 슬롯 → 에셋) 자리다. 칸만 이 층이 들고 적용은 임포터 · Extract Materials 가 한다.
     */
    REFLECT()
    struct SW_API AssetMaterialRemap
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        string _slot; ///< 원본 모델 안의 머티리얼 이름(대소문자 그대로)
        PROPERTY( Required )
        string _material; ///< 대신 쓸 머티리얼의 GUID 참조 글(`AssetIndex::makeReferenceText`)

        [[nodiscard]] bool operator==( const AssetMaterialRemap& other ) const { return _slot == other._slot && _material == other._material; }
    };

    /**
     * @struct AssetMeta
     * @brief 원본 곁의 서술 `<파일>.meta` 한 장입니다 — `<AssetMeta _guid="…" _source="…"/>`. 읽고 쓰는 곳은 이 구조체 하나입니다.
     * @details `_source` 는 원본의 자리(`AssetSourceAddress`)다 — 곁의 파일 이름이거나, 원본을 저장소 밖에 두면 그 내용 주소다.
     *          그 에셋만의 임포트 예외는 `_listImportOverride` 에 차이만 든다(기본값은 폴더 규칙 — 우선순위는 프리셋 < 규칙 < 서술). 모르는 속성 · 빠진 칸은 오류다(엄격한 읽기).
     */
    REFLECT()
    struct SW_API AssetMeta
    {
        REFLECT_BODY();

        /** @brief 서술 파일의 접미사입니다. */
        static constexpr string_view kExtension = ".meta";

        PROPERTY( Required )
        string _guid; ///< 정체성(`AssetGUID` 글 표기)
        PROPERTY( Required )
        string _source; ///< 원본의 자리(`AssetSourceAddress` 글 표기)
        PROPERTY()
        vector<AssetImportOverride> _listImportOverride; ///< 이 에셋만의 임포트 예외(비면 쓰지 않는다)
        PROPERTY()
        vector<AssetImportOutput> _listOutput; ///< 임포트 산출물 표(이름 순 — 임포터가 결과에 맞춘다). 임포트하지 않는 원본은 비어 있다
        PROPERTY()
        vector<AssetMaterialRemap> _listMaterialRemap; ///< 머티리얼 슬롯 리맵(비면 쓰지 않는다 — 모델이 낸 머티리얼을 그대로 쓴다). 복사는 임포트 예외처럼 지킨다

        /** @brief XML 글로 씁니다. */
        string toXML() const;
        /**
         * @brief @p text 를 엄격하게 읽고 GUID 를 돌려줍니다. 읽지 못하거나 GUID · 원본 자리 · 리맵의 머티리얼(`guid:` 참조)이 글 표기가 아니거나 리맵 슬롯이 겹치면
         *        @p sourceLabel 과 이유를 오류로 남기고 없음입니다.
         */
        [[nodiscard]] optional<AssetGUID> parseXML( string_view text, string_view sourceLabel );
        /** @brief @p text 에서 GUID 칸만 찾아 읽습니다(파싱 없음, 결함 알림 없음 — 수천 장을 훑는 색인용). 칸이 없거나 글 표기가 아니면 없음입니다. 엄격한 읽기는 `parseXML` 입니다. */
        [[nodiscard]] static optional<AssetGUID> findGUID( string_view text );
        /**
         * @brief 산출물 이름 @p outputName(대소문자 무시)의 GUID 입니다. 표에 줄이 있으면 그 GUID, 없으면 원본 GUID 와 이름에서 만든 값(`AssetGUID::fromName`)입니다.
         * @details 줄이 없을 때의 값은 임포트가 그 줄에 적을 값과 같다. 그래서 표를 쓰지 않는 실행(자동 실행의 임포트 · 쿠킹 · 런타임 색인)도 파일을 건드리지 않고 같은 정체성을 읽는다.
         *          줄의 GUID 나 원본 GUID 가 글 표기가 아니면 없음입니다.
         */
        [[nodiscard]] optional<AssetGUID> findOutputGUID( string_view outputName ) const;
        /** @brief 산출물 표에서 이름 @p outputName(대소문자 무시)의 줄입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const AssetImportOutput* findOutputRow( string_view outputName ) const;
        /** @brief 원본을 @p sourcePath 로 옮긴 서술로 고칩니다 — 이름만 바꾸고 GUID · 내용 주소 · 임포트 예외 · 산출물 표는 그대로입니다(읽은 서술에만 부른다). */
        void renameSource( string_view sourcePath );
        /** @brief 원본 에셋 id @p sourcePath 의 서술 id(`<id>.meta`)입니다 — 색인 키 · 오류 표시용 글. 디스크 자리는 `AbsolutePath` 판입니다. */
        static string makePath( string_view sourcePath );
        /** @brief @p path 가 서술 id(`<id>.meta`, 대소문자 무시)인지입니다. */
        [[nodiscard]] static bool isSidecarPath( string_view path );
        /** @brief 서술 id @p sidecarPath 의 원본 에셋 id(`.meta` 를 뗀 앞부분)입니다. @p sidecarPath 는 `isSidecarPath` 가 참이어야 한다. */
        [[nodiscard]] static string_view getSourcePath( string_view sidecarPath );
        /** @brief 원본 디스크 경로 @p sourcePath 의 서술 디스크 경로(`<경로>.meta`)입니다 — 글로 잇고 다시 올리지 않는다(`AbsolutePath::appendSuffix`). */
        [[nodiscard]] static AbsolutePath makePath( const AbsolutePath& sourcePath ) { return sourcePath.appendSuffix( kExtension ); }
        [[nodiscard]] static DiskPath     makePath( const DiskPath& sourcePath ) { return sourcePath.appendSuffix( kExtension ); }
        /** @brief 디스크의 원본 @p sourcePath 곁에 @p guid · @p listOverride · @p listMaterialRemap 의 서술을 씁니다 — 새 서술을 쓰는 곳은 이 함수 하나다. 지면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool saveSidecar( const AbsolutePath& sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& listOverride = {},
                                               const vector<AssetMaterialRemap>& listMaterialRemap = {} );

    private:
        /**
         * @brief 곁의 원본 @p sourcePath 에 @p guid 를 주는 서술 글입니다. 임포트 예외 @p listOverride · 산출물 표 @p listOutput · 머티리얼 리맵 @p listMaterialRemap 을 함께 든다.
         * @details 복사는 예외 · 리맵을 지키고 표는 비운다 — 복사본의 산출물은 새 원본 GUID 로 다시 임포트한다(같은 GUID 두 벌이 되지 않게). 옮기기는 `renameSource` 다.
         */
        FUNCTION( TestCallable )
        static string makeText( string_view sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& listOverride = {}, const vector<AssetImportOutput>& listOutput = {},
                                const vector<AssetMaterialRemap>& listMaterialRemap = {} );
    };
} // namespace sw
