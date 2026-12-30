/**
 * @file AssetIdentityScan.h
 * @brief 콘텐츠 루트를 훑어 지은 저작 색인 층(`AssetIdentityScan`)과, 짓다 만난 정체성 결함입니다.
 * @details 결함(겹친 GUID · 짝 없는 `.meta` · `.meta` 없는 파일)은 모두 문제 목록으로 낸다 — 고르거나 새 GUID 로 메우지 않는다(폴백 없음).
 *          개발 실행은 이 층을 런타임 색인(`AssetIndex`)에 건다(`AssetManager`), 배포 구성은 팩마다 든 `assetindex.xml`(`AssetPackIndex`)을 건다. GUID ↔ 에셋 id 조회는 합친 `AssetIndex` 하나가 한다.
 *          `.meta` · 리다이렉트 표를 XML 로 읽어서 직렬화 폴더에 둔다. 언리얼 AssetRegistry 도 CoreUObject 직렬화 위에 있다(콘텐츠 경로 층은 이것을 모른다). keep-old-name
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Content/AssetIndex.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbsolutePath;
    class AssetScanCache;
    struct AssetIdentityRules;

    /** @brief 색인을 짓다 만난 결함의 종류입니다. 글(`EnumNameCache::getEnumText`)은 `AssetIdentityIssue::toString` 의 형식 글이고, 둘째 `%#` 는 겹친 GUID 만 씁니다. */
    ENUM()
    enum class AssetIdentityIssueType : uint8
    {
        DuplicateGUID   ENUMERATOR( Text = "%#: has the same GUID as %# - a copy needs a new GUID (py -3 -m Scripts asset-ids --fix)" ),         ///< 두 파일이 같은 GUID 를 든다(복사)
        MissingMeta     ENUMERATOR( Text = "%#: has no .meta beside it (py -3 -m Scripts asset-ids --fix)" ),                                    ///< 원본 곁에 `.meta` 가 없다
        OrphanMeta      ENUMERATOR( Text = "%#: its source file is missing - move the .meta with the file or let asset-ids --fix reattach it" ), ///< `.meta` 곁에 원본이 없고 저장소 주소도 아니다(원본만 옮기거나 지웠다)
        InvalidMeta     ENUMERATOR( Text = "%#: the .meta is unreadable or names another source file" ),                                         ///< `.meta` 를 읽지 못했다 · 원본 이름이 맞지 않는다 · 곁에 원본이 있는데 저장소 주소를 적었다
        InvalidRedirect ENUMERATOR( Text = "%#: an <IdentityRedirect> row of the redirect table is malformed (see the log)" ),                   ///< 리다이렉트 표(`redirects.xml`)의 정체성 대체 줄이 틀렸다
        Unreadable      ENUMERATOR( Text = "%#: could not be read" ),                                                                            ///< 파일을 읽지 못했다
    };

    /** @brief 결함 하나입니다. `_otherAssetID` 는 겹친 GUID 의 다른 쪽입니다. */
    struct SW_API AssetIdentityIssue
    {
        AssetIdentityIssueType _type{ AssetIdentityIssueType::Unreadable };
        string                 _assetID;
        string                 _otherAssetID;

        /** @brief 사람이 읽는 한 줄입니다. */
        string toString() const;
    };

    /** @brief 색인을 지을 파일 하나입니다 — 에셋 id 와, 판정이 글을 보는 파일(`.meta` · 리다이렉트 표)이면 그 글입니다. */
    struct AssetIdentityFile
    {
        string _assetID;
        string _text; ///< `.meta` · 리다이렉트 표만 — 그 밖은 비어도 된다
    };

    /** @brief 저작 색인 층과 짓다 만난 결함입니다. */
    REFLECT( DevReflect )
    struct SW_API AssetIdentityScan
    {
        REFLECT_BODY( DevReflect );
        AssetIndexLayer            _layer{};     ///< 정체성마다 한 줄. 줄 순서는 정하지 않는다
        vector<AssetIdentityIssue> _listIssue{}; ///< 결함이 있는 파일은 층에 들지 않는다

        /** @brief 훑기 캐시에 두는 글(`.meta` · 리다이렉트 표)의 판입니다. 남기는 글의 규칙을 바꾸면 올린다. */
        static constexpr uint32 kPayloadVersion = 1;

        /**
         * @brief 콘텐츠 뿌리 @p contentRoot(`Content`)의 모든 도메인(`AssetPaths::collectContentDomains` — 배포 · 원본 · 개발 전용, 있는 것만)을 훑어 층을 짓습니다. 정체성을 드는 파일만 읽는다.
         * @details 폴더를 훑지 못하면 `Unreadable` 하나를 낸다. @p pCache(판 `kPayloadVersion`)를 주면 크기 · 시각이 그대로인 파일은 열지 않고 그 줄을 쓴다.
         */
        [[nodiscard]] static AssetIdentityScan run( const AbsolutePath& contentRoot, const AssetIdentityRules& rules, AssetScanCache* pCache = nullptr );

    private:
        /**
         * @brief 파일 목록에서 층을 짓습니다(디스크를 보지 않는다 — 단위 테스트 · 파이썬 도구와 같은 규칙).
         * @details 겹친 GUID 는 에셋 id 순으로 먼저 온 쪽만 층에 남는다.
         *          원본 `.meta` 산출물 표의 줄은 산출물이 디스크에 없어도 정체성으로 오른다. 곁 `.meta` 가 없는 파일은 원본 `.meta` 가 그 자리를 내면
         *          산출물이다 — 표에 이름이 없으면 `AssetMeta::findOutputGUID` 의 값(원본 GUID + 이름)으로 오르고, 내는 원본이 없으면 `.meta` 가 빠진 결함이다.
         *          판정은 파이썬 `asset_guid.evaluate_identities` 와 같다(공통 사례 `Test/Unit/Engine/Data/Asset/AssetIdentityCases.json`).
         */
        FUNCTION( TestCallable )
        static AssetIdentityScan create( const vector<AssetIdentityFile>& listFile, const AssetIdentityRules& rules );
    };
} // namespace sw
