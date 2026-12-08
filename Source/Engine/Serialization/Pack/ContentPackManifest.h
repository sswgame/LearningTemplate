/**
 * @file ContentPackManifest.h
 * @brief 콘텐츠 팩 하나의 선언 파일(`<팩 루트>/<팩 이름>.pack.xml`)입니다. 팩이 가진 데이터를 종류(kind)마다 에셋 GUID 로 적고, 읽어도 되는 다른 팩을 의존으로 적는다.
 * @details 런타임이 "이 팩의 아이템 카탈로그" 를 찾을 때 경로 규칙(`<팩>/data/items.xml`)으로 자리를 짓지 않고 이 선언을 푼다. 파일을 옮겨도 GUID 는 그대로라 찾기가 바뀌지 않는다.
 *          언리얼 Game Feature 플러그인의 `.uplugin` 과 Primary Asset 규칙, 유니티 Addressables 그룹과 같은 자리다(기억에 의존한 비교). 선언이 없으면 오류이고 경로로 대신 찾지 않는다.
 *          - 항목 `<Data kind owner? asset|folder/>`: `owner` 는 팩 안 묶음 하나(미니게임)만 쓰는 데이터다. 한 묶음에서 같은 종류를 팩 공용과 묶음 전용 둘 다 적으면 어느 쪽인지 모호해 오류다.
 *          - 폴더 종류(외형 `appearance`)는 파일 묶음이라 GUID 가 없어 팩 루트 기준 폴더(`folder`)를 적는다.
 *          - 의존 `<Depends pack/>`: 다른 팩의 데이터를 읽는 쪽(게임 설정 `<RequiredData kind pack>`)은 그 팩을 의존으로 적어야 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Content/AssetGUID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 매니페스트의 데이터 한 줄(`<Data kind owner asset folder/>`)입니다. `asset` 과 `folder` 가운데 하나만 적는다. */
    REFLECT()
    struct SW_API ContentPackDataParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _kind{};
        PROPERTY()
        string _owner{};
        PROPERTY()
        string _asset{};
        PROPERTY()
        string _folder{};
    };

    /** @brief 매니페스트의 의존 한 줄(`<Depends pack/>`)입니다. */
    REFLECT()
    struct SW_API ContentPackDependsParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _pack{};
    };

    /** @brief 읽은 데이터 한 줄입니다. GUID 와 폴더 가운데 하나만 있다. */
    struct ContentPackEntry
    {
        string              _kind;
        string              _owner;  ///< 비면 팩 공용
        optional<AssetGUID> _guid;   ///< 파일 종류의 에셋
        string              _folder; ///< 폴더 종류의 팩 루트 기준 폴더
    };

    /**
     * @class ContentPackManifest
     * @brief 파일 머리말 참고. 읽은 뒤에는 바꾸지 않는다.
     */
    class SW_API ContentPackManifest
    {
    public:
        static constexpr string_view kFileSuffix = ".pack.xml";

        /**
         * @brief 지금 읽는 콘텐츠의 팩 루트(낮은 우선순위가 앞)를 @p outListPackRoot 에 채웁니다. 쿠킹본은 마운트한 도메인 팩이고, 소스는 팩 쿠커가 굽는 도메인(`engine` · `common` · `game/<팩>`)이다.
         * @return 목록을 끝까지 내지 못하면 false 입니다.
         */
        [[nodiscard]] static bool collectContentPackRoots( vector<string>& outListPackRoot );
        /** @brief 팩 @p packRoot(`game/playground`)의 매니페스트 에셋 id(`game/playground/playground.pack.xml`)입니다. */
        [[nodiscard]] static string makeAssetID( string_view packRoot );
        /** @brief 매니페스트 글을 읽습니다. 모르는 원소 · 속성, `asset` 과 `folder` 를 둘 다 적거나 하나도 적지 않은 줄, 같은 (종류, 소유) 두 줄, 같은 의존 두 줄은 오류입니다. */
        [[nodiscard]] static expected<ContentPackManifest> parseText( string_view xmlText, string_view sourceName );
        /** @brief 팩 @p packRoot 의 매니페스트를 콘텐츠 입구(`AssetIO`)로 읽습니다. 없거나 틀리면 그 이유입니다. */
        [[nodiscard]] static expected<ContentPackManifest> load( string_view packRoot );
        /**
         * @brief 팩 @p packRoot 의 종류 @p kind 를 풀어 에셋 id(폴더 종류면 폴더 id)를 돌려줍니다.
         * @details @p owner 가 비지 않았으면 그 묶음 전용 줄을 먼저 보고, 없으면 팩 공용 줄이다. 둘 다 있으면 모호해 오류다. GUID 는 에셋 색인(`AssetIndex::resolve`)으로 푼다.
         * @return 매니페스트가 없거나, 그 종류의 줄이 없거나, GUID 가 색인에 없으면 그 이유입니다.
         */
        [[nodiscard]] static expected<string> resolveKind( string_view packRoot, string_view kind, string_view owner );

        /**
         * @brief 종류 @p kind 의 줄을 고릅니다(`resolveKind` 와 같은 규칙 — 소유 줄이 먼저, 둘 다 있으면 모호). @p packRoot 는 오류 글에만 쓴다.
         * @details GUID 를 다른 색인으로 푸는 쪽(쿠커는 쿠킹 입력에서 푼다)이 이 줄을 받아 `makeEntryID` 로 에셋 id 를 만든다.
         */
        [[nodiscard]] expected<const ContentPackEntry*> findKind( string_view packRoot, string_view kind, string_view owner ) const;
        /** @brief 줄 @p entry 의 에셋 id 입니다. 폴더 줄은 팩 루트에 폴더를 붙이고, GUID 줄은 부르는 쪽이 푼 @p guidAssetID 다(없으면 색인에 없다는 오류). */
        [[nodiscard]] static expected<string> makeEntryID( string_view packRoot, const ContentPackEntry& entry, optional<string> guidAssetID );
        /** @brief (종류, 소유)가 정확히 같은 줄입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const ContentPackEntry* findEntry( string_view kind, string_view owner ) const;
        /** @brief @p packRoot 를 의존으로 적었으면 true 입니다. */
        [[nodiscard]] bool hasDependency( string_view packRoot ) const;
        /** @brief 종류 @p kind 의 묶음 전용 줄의 소유 이름을 적은 순서로 @p outListOwner 에 채웁니다(미니게임 목록). */
        void collectOwners( string_view kind, vector<string>& outListOwner ) const;

        const vector<ContentPackEntry>& getEntries() const { return _listEntry; }
        const vector<string>&           getDependencies() const { return _listDependency; }

    private:
        vector<string>           _listDependency;
        vector<ContentPackEntry> _listEntry;
    };
} // namespace sw
