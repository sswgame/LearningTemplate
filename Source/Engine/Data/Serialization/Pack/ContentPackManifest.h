/**
 * @file ContentPackManifest.h
 * @brief 콘텐츠 팩 하나의 선언 파일(`<팩 루트>/<팩 이름>.pack.xml`)입니다. 팩이 가진 데이터를 에셋 GUID 로 적고, 읽어도 되는 다른 팩을 의존으로 적는다.
 * @details 런타임이 "이 팩의 아이템 카탈로그" 를 찾을 때 경로 규칙(`<팩>/definitions/<이름>.xml`)으로 자리를 짓지 않고 이 선언을 푼다. 파일을 옮겨도 GUID 는 그대로라 찾기가 바뀌지 않는다.
 *          언리얼 Game Feature 플러그인의 `.uplugin` 과 Primary Asset 규칙, 유니티 Addressables 그룹과 같은 자리다(기억에 의존한 비교). 선언이 없으면 오류이고 경로로 대신 찾지 않는다.
 *          - 항목 `<Data owner? asset/>`: 종류(type)는 그 파일의 접미사다(`a.monsters.xml` → `monsters`, `makeAssetType`). `owner` 는 팩 안 묶음 하나(미니게임)만 쓰는 데이터다. 팩 공용 줄이 있는 종류를 묶음 전용으로도 적으면 그 묶음에서만 전용 줄이 대신한다. `asset` 은 그 팩 안의 에셋만 된다(`makeEntryID`).
 *          - 폴더 종류(외형 `appearance`)는 파일 묶음이라 GUID · 접미사가 없어 `<Data type owner? folder/>` 로 종류와 팩 루트 기준 폴더를 적는다.
 *          - 의존 `<Depends pack/>`: 게임이 싣는 팩은 게임 팩과 의존을 따라 닿는 팩이다(`ContentPackList`). 다른 팩의 데이터를 읽는 쪽(게임 설정 `<RequiredData type pack>`)은 그 팩이 목록에 있어야 한다.
 *          - 머리 `<ContentPack automationOnly="true">`: 자동화 · 편집기만 읽는 팩이다. 자동화 실행기가 없는 쿠킹(배포 · 전용 서버)과 배포 패키징이 그 팩을 뺀다.
 *          - 머리 `<ContentPack dlcAppID="…">`: 스토어가 파는 DLC 의 AppID 다. DLC 팩(`dlc/<이름>`)은 꼭 적고 다른 팩은 적지 못한다(`validateForPack`). 쿠커가 팩 헤더에 옮겨 적고 마운트가 소유를 묻는다(`PackManager`).
 *            DLC 팩은 아무도 의존으로 적지 않는다 — 사지 않은 플레이어에게는 그 팩이 붙지 않아 의존한 쪽이 뜨지 못한다. 게임의 팩 목록에는 붙은 DLC 가 뒤에 더해진다(`ContentPackList::load`).
 *          - 팩끼리의 차례는 여기 적지 않는다. 낱개 파일과 팩이 함께 따르는 설정의 검색 차례(`AssetSearchOrder`) 하나다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Content/AssetGUID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 매니페스트 머리(`<ContentPack automationOnly dlcAppID/>`)입니다. */
    REFLECT()
    struct SW_API ContentPackParams
    {
        REFLECT_BODY();

        PROPERTY()
        bool _bAutomationOnly{ SW_FALSE }; ///< 참이면 자동화 · 편집기 전용 팩이다(배포본에 싣지 않는다)
        PROPERTY()
        uint32 _dlcAppID{ 0 }; ///< 스토어의 DLC AppID. 0 이면 DLC 가 아니다
    };

    /** @brief 매니페스트의 데이터 한 줄(`<Data owner asset/>` 또는 `<Data type owner folder/>`)입니다. 종류는 폴더 줄만 적는다. */
    REFLECT()
    struct SW_API ContentPackDataParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _type{};
        PROPERTY()
        string _owner{};
        PROPERTY()
        string _asset{};
        PROPERTY()
        string _folder{};
    };

    /** @brief 매니페스트의 의존 한 줄(`<Depends pack automationOnly/>`)입니다. 읽은 그대로 매니페스트가 든다. */
    REFLECT()
    struct SW_API ContentPackDependency
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _pack{};
        PROPERTY()
        bool _bAutomationOnly{ SW_FALSE }; ///< 자동화 전용 팩(머리 `automationOnly`)에 기대는 줄이다 — 그 팩을 싣지 않은 구성(배포)에는 없어도 된다
    };

    /** @brief 읽은 데이터 한 줄입니다. GUID 와 폴더 가운데 하나만 있다. 종류는 `ContentPackManifest::makeEntryType` 으로 읽는다. */
    struct ContentPackEntry
    {
        string              _folderType; ///< 폴더 종류의 이름
        string              _owner;      ///< 비면 팩 공용
        optional<AssetGUID> _guid;       ///< 파일 종류의 에셋
        string              _folder;     ///< 폴더 종류의 팩 루트 기준 폴더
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
         * @brief 지금 읽는 콘텐츠의 팩 루트(낮은 우선순위가 앞)를 @p outListPackRoot 에 채웁니다. 쿠킹본은 마운트한 도메인 팩이고, 소스는 팩 쿠커가 굽는 도메인(공용 팩과 `AssetPaths::collectProjectDomains`)이다.
         * @return 쿠킹본인데 팩을 올린 매니저가 없으면 false 입니다.
         */
        [[nodiscard]] static bool collectContentPackRoots( vector<string>& outListPackRoot );
        /** @brief 팩 @p packRoot(`game`)의 매니페스트 에셋 id(`game/game.pack.xml`)입니다. */
        [[nodiscard]] static string makeAssetID( string_view packRoot );
        /** @brief 매니페스트 글을 읽습니다. 모르는 원소 · 속성, `asset` 과 `folder` 를 둘 다 적거나 하나도 적지 않은 줄, 종류를 적은 파일 줄 · 적지 않은 폴더 줄, 같은 의존 두 줄은 오류입니다. */
        [[nodiscard]] static expected<ContentPackManifest> parseText( string_view xmlText, string_view sourceName );
        /** @brief 팩 @p packRoot 의 매니페스트를 콘텐츠 입구(`AssetIO`)로 읽습니다. 없거나 틀리면 그 이유입니다. */
        [[nodiscard]] static expected<ContentPackManifest> load( string_view packRoot );
        /**
         * @brief 이 매니페스트를 팩 @p packRoot 의 것으로 써도 되는지 봅니다 — DLC 팩(`dlc/<이름>`)만 `dlcAppID` 를 꼭 적고, 의존에 DLC 팩을 적은 팩은 없다.
         * @details AppID 가 빠진 DLC 팩은 소유를 묻지 않고 누구에게나 붙는다. 팩 목록 · 쿠커가 모두 이 판정을 지난다.
         */
        [[nodiscard]] expected<void> validateForPack( string_view packRoot ) const;
        /**
         * @brief 팩 @p packRoot 가 싣는 팩 목록(`ContentPackList::load`)에서 종류 @p type 를 풀어 에셋 id(폴더 종류면 폴더 id)를 돌려줍니다.
         * @details 규칙은 `ContentPackList::findType` 다. GUID 는 에셋 색인(`AssetIndex::resolve`)으로 푼다. 여러 종류를 풀 쪽은 목록을 한 번 읽어 `ContentPackList::resolveType` 를 부른다.
         * @return 목록의 매니페스트가 없거나, 그 종류의 줄이 없거나 두 팩이 적었거나, GUID 가 색인에 없으면 그 이유입니다.
         */
        [[nodiscard]] static expected<string> resolveType( string_view packRoot, string_view type, string_view owner );

        /**
         * @brief 줄 @p entry 의 에셋 id 입니다. 폴더 줄은 팩 루트에 폴더를 붙이고, GUID 줄은 부르는 쪽이 푼 @p guidAssetID 다(없으면 색인에 없다는 오류).
         * @details GUID 가 팩 밖의 에셋이면 오류다. 데이터 줄은 그 팩의 에셋만 적는다(언리얼 GameFeature 플러그인이 제 Content 만 등록하는 자리). 런타임 풀기 · 선언 표 · 쿠커가 모두 이 함수를 지난다.
         */
        [[nodiscard]] static expected<string> makeEntryID( string_view packRoot, const ContentPackEntry& entry, optional<string> guidAssetID );
        /** @brief 에셋 @p assetID 의 데이터 종류 이름입니다 — 확장자 앞의 접미사(`a.monsters.xml` → `monsters`)이고, 접미사가 없으면 줄기다(`flags.xml` → `flags`). */
        [[nodiscard]] static string makeAssetType( string_view assetID );
        /**
         * @brief 줄 @p entry 의 종류입니다. 폴더 줄은 적은 이름이고, GUID 줄은 부르는 쪽이 푼 @p guidAssetID 의 접미사다(`makeAssetType`).
         * @return GUID 줄인데 @p guidAssetID 가 없으면 빈 글입니다. 쿠킹본의 공용 팩은 게임이 쓰지 않는 줄의 에셋을 싣지 않아 그런 줄이 있다.
         */
        [[nodiscard]] static string makeEntryType( const ContentPackEntry& entry, const optional<string>& guidAssetID );
        /** @brief 에셋 @p assetID 가 팩 @p packRoot 안(루트 자체는 아님)이면 true 입니다. */
        [[nodiscard]] static bool isInPack( string_view packRoot, string_view assetID );
        /** @brief @p packRoot 를 의존으로 적었으면 true 입니다. */
        [[nodiscard]] bool hasDependency( string_view packRoot ) const;
        /** @brief 두 팩 루트가 같은 팩인지 봅니다(끝 `/` 를 떼고 대소문자를 가리지 않는다). 팩 루트 비교는 모두 이 판정 하나를 쓴다. */
        [[nodiscard]] static bool isSamePackRoot( string_view left, string_view right );
        /** @brief 머리에 `automationOnly="true"` 를 적었으면 true 입니다. */
        [[nodiscard]] bool isAutomationOnly() const { return _bAutomationOnly; }
        /** @brief 머리의 `dlcAppID` 입니다. DLC 가 아니면 0 입니다. */
        [[nodiscard]] uint32 getDLCAppID() const { return _dlcAppID; }

        const vector<ContentPackEntry>&      getEntries() const { return _listEntry; }
        const vector<ContentPackDependency>& getDependencies() const { return _listDependency; }

    private:
        vector<ContentPackDependency> _listDependency;
        vector<ContentPackEntry>      _listEntry;
        uint32                        _dlcAppID{ 0 };
        bool                          _bAutomationOnly{ SW_FALSE };
    };

    /** @brief 팩 목록의 팩 하나입니다. */
    struct ContentPackListEntry
    {
        string              _packRoot; ///< 팩 루트(끝의 `/` 를 뗀 글)
        ContentPackManifest _manifest;
    };

    /** @brief 팩 목록에서 고른 줄 하나와 그 줄을 적은 팩입니다. 목록보다 오래 쓰지 않는다. */
    struct ContentPackTypeMatch
    {
        const string*           _pPackRoot;
        const ContentPackEntry* _pEntry;
    };

    /**
     * @class ContentPackList
     * @brief 게임 하나가 싣는 팩 목록입니다. 게임 팩을 맨 앞에 두고, 매니페스트의 `<Depends>` 를 적은 차례로 너비 우선으로 따라가 닿는 팩을 한 번씩 담는다. 붙은 DLC 팩은 그 뒤다.
     * @details 런타임 · 편집기 · 쿠커가 "게임의 팩" 을 이 목록 하나로 본다. 같은 팩인지는 끝의 `/` 를 떼고 대소문자를 무시해 견준다(`ContentPackManifest::hasDependency` 와 같다).
     *          목록의 팩마다 매니페스트가 있어야 한다. 하나라도 없거나 틀리면 오류이고, 그 팩을 빼고 목록을 만들지 않는다.
     *          예외는 자동화 전용 의존(`<Depends automationOnly="true">`)뿐이다 — 그 팩을 굽지 않은 배포본에는 매니페스트가 없어 목록에서 빠진다(언리얼 `.uplugin` 의 `Optional` 의존 자리).
     *          의존 줄의 `automationOnly` 는 그 팩 머리의 `automationOnly` 와 같아야 한다(다르면 오류) — 자동화 전용 팩을 배포 팩이 모르고 기대지 않게 한다.
     *          파이썬 쪽 같은 규칙은 `Scripts/assets/pack_files.py` 의 `_read_pack_list` 이고, 두 쪽 테스트가 사례 파일 `Test/Unit/Engine/Data/Serialization/Pack/ContentPackListCases.json` 을 함께 읽는다.
     *          언리얼 Game Feature 플러그인이 `.uplugin` 의 `Plugins` 의존을 따라 함께 켜지는 것과 같은 자리다(기억에 의존한 비교).
     */
    class SW_API ContentPackList
    {
    public:
        /** @brief GUID → 에셋 id 풀기입니다. 런타임은 `AssetIndex::resolve`, 쿠커는 쿠킹 입력이다. 못 풀면 없음이다. */
        using ResolveAssetDelegate = Delegate<optional<string>( const AssetGUID& )>;

        /**
         * @brief 게임 팩 @p gamePackRoot 의 목록을 콘텐츠 입구(`ContentPackManifest::load`)로 읽습니다.
         * @details 게임 팩(`constant::path::kGamePack`)이면 지금 읽는 콘텐츠의 DLC(쿠킹본은 붙은 팩, 소스는 폴더가 있는 것 전부)도 담는다. 공용 팩 하나의 목록에는 DLC 가 없다.
         */
        [[nodiscard]] static expected<ContentPackList> load( string_view gamePackRoot );
        /**
         * @brief `load` 와 같은 목록을 엔진 서비스(팩 매니페스트 종류 칸)가 들고 있는 것에서 줍니다. 처음 물을 때 읽고, 종류 표와 같은 때(팩을 붙이고 뗄 때 · 매니페스트를 고칠 때) 다시 읽는다.
         * @details 게임 실행 중 자주 묻는 쪽(미니게임 정의 · 종류 풀기)이 쓴다. 기동 앞 단계(선언 표 · 마운트 검사)와 쿠커는 `load` · `loadWith` 로 그때 읽는다.
         *          들고 있는 판을 함께 쥐어 돌려준다(부를 때마다 목록을 복사하지 않는다). 다시 읽어도 쥔 판은 그대로다.
         */
        [[nodiscard]] static expected<shared_ptr<const ContentPackList>> loadCached( string_view gamePackRoot );
        /**
         * @brief `load` 와 같은 규칙으로 읽되 매니페스트는 @p loadManifest( string_view 팩 루트 ) → `expected<ContentPackManifest>` 로 읽습니다.
         * @details 쿠커(쿠킹 입력에서 읽는다) · 테스트(글에서 읽는다)가 쓴다.
         * @param listDLCPackRoot 게임에 붙는 DLC 팩(`selectDLCPackRoots`)입니다. 게임 팩의 의존을 다 담은 뒤에 더하고, DLC 가 적은 의존도 따라간다 — 본편 팩의 차례는 DLC 와 상관없이 같다.
         */
        template <typename TLoadManifest>
        [[nodiscard]] static expected<ContentPackList> loadWith( string_view gamePackRoot, const vector<string>& listDLCPackRoot, TLoadManifest&& loadManifest );
        /** @brief 팩 루트 @p listPackRoot 가운데 DLC 팩(`AssetPaths::isDLCPack`)을 이름 차례로 고릅니다. */
        [[nodiscard]] static vector<string> selectDLCPackRoots( const vector<string>& listPackRoot );

        /**
         * @brief 목록 전체에서 종류 @p type 의 줄을 고릅니다.
         * @details @p owner 가 비지 않았으면 그 묶음 전용 줄을 먼저 보고, 없으면 팩 공용 줄이다.
         *          같은 (종류, 소유) 줄이 둘이면(한 팩 안이든 두 팩이든) 오류다(어느 것인지 정할 수 없다). GUID 줄의 종류는 @p resolveAsset 가 푼 에셋의 접미사라 묻는 때마다 푼다 —
         *          목록을 든 채 색인을 다시 지어도 종류가 낡지 않는다. GUID 를 다른 색인으로 푸는 쪽(쿠커)은 이 줄을 받아 `ContentPackManifest::makeEntryID` 를 부른다.
         */
        [[nodiscard]] expected<ContentPackTypeMatch> findType( string_view type, string_view owner, const ResolveAssetDelegate& resolveAsset ) const;
        /** @brief `findType` 로 고른 줄의 에셋 id 입니다. GUID 는 에셋 색인(`AssetIndex::resolve`)으로 푼다. */
        [[nodiscard]] expected<string> resolveType( string_view type, string_view owner ) const;
        /**
         * @brief 종류 @p type 의 팩 공용 줄을 팩마다 풀어 에셋 id 를 목록 차례로 돌려줍니다. 줄이 없는 팩은 건너뜁니다.
         * @details 팩마다 파일 하나를 두고 모두 합쳐 보는 종류(미니게임 정의)가 쓴다. `resolveType` 은 게임에 하나뿐인 종류라 두 팩이 적으면 오류다.
         * @return 묶음 전용(`owner`) 줄이 있거나 풀지 못한 줄이 있으면 그 이유입니다.
         */
        [[nodiscard]] expected<vector<string>> resolveTypeInEveryPack( string_view type ) const;
        /** @brief 팩 @p packRoot 가 목록에 있으면 true 입니다. */
        [[nodiscard]] bool contains( string_view packRoot ) const;
        /** @brief 목록의 팩 루트를 목록 차례(게임 팩이 먼저)로 돌려줍니다. */
        [[nodiscard]] vector<string> collectPackRoots() const;
        /**
         * @brief 목록 가운데 이 게임 몫의 팩(공용 팩 `isSharedPack` 밖)을 목록 차례로 돌려줍니다.
         * @details 공용 팩은 모든 게임이 싣는다 — 게임 하나의 쿠킹 규칙 · 루트를 거기에 걸면 다른 게임에 샌다.
         */
        [[nodiscard]] vector<string> collectGameOwnedPackRoots() const;
        /** @brief @p packRoot 가 모든 게임이 늘 싣는 공용 팩(`constant::path::kArrSharedPack`)이면 true 입니다. */
        [[nodiscard]] static bool isSharedPack( string_view packRoot );

        /** @brief 게임 팩(목록의 맨 앞)입니다. */
        const string&                       getGamePackRoot() const { return _listPack.front()._packRoot; }
        const vector<ContentPackListEntry>& getPacks() const { return _listPack; }

    private:
        /** @brief 읽는 동안만 쓰는 팩마다의 표시입니다(`_listPack` 과 같은 차례). */
        struct PackLoadState
        {
            bool _bAutomationOnly{ false }; ///< 처음 적은 의존 줄의 `automationOnly`
            bool _bMissing{ false };        ///< 매니페스트가 없어 건너뛴 자동화 전용 팩
        };

        /** @brief @p packRoot 가 비지 않았고 목록에 없으면 빈 매니페스트로 뒤에 더하고 true 입니다. @p bAutomationOnly 는 처음 적은 의존 줄의 `automationOnly` 다. */
        bool appendUnlisted( string_view packRoot, bool bAutomationOnly, vector<PackLoadState>& inoutListState );
        /**
         * @brief 읽기를 마칩니다 — 팩마다 `ContentPackManifest::validateForPack` 을 보고, 의존 줄마다 `automationOnly` 가 그 팩 머리와 같은지 보고, 매니페스트가 없어 건너뛴 자동화 전용 팩을 목록에서 뺍니다.
         * @return 자동화 전용이 아닌 줄이 없는 팩에 기대거나 두 칸이 다르거나, 두 DLC 가 같은 `dlcAppID` 를 적었으면 그 이유입니다.
         */
        [[nodiscard]] expected<void> finishLoad( const vector<PackLoadState>& listState );

    private:
        vector<ContentPackListEntry> _listPack;
    };

    template <typename TLoadManifest>
    expected<ContentPackList> ContentPackList::loadWith( string_view gamePackRoot, const vector<string>& listDLCPackRoot, TLoadManifest&& loadManifest )
    {
        ContentPackList       list;
        vector<PackLoadState> listState;
        if ( list.appendUnlisted( gamePackRoot, false, listState ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the game has no pack root - its pack list is unknown", gamePackRoot } );
        size_t dlcIndex = 0;
        for ( size_t packIndex = 0; packIndex < list._listPack.size() || dlcIndex < listDLCPackRoot.size(); )
        {
            if ( packIndex == list._listPack.size() )
            {
                (void)list.appendUnlisted( listDLCPackRoot[dlcIndex++], false, listState ); // 앞 팩의 의존을 다 담았다 — 다음 DLC 를 잇는다
                continue;
            }
            const size_t                  currentIndex = packIndex++;
            expected<ContentPackManifest> manifest     = loadManifest( string_view( list._listPack[currentIndex]._packRoot ) );
            if ( manifest.has_value() == false )
            {
                // 자동화 전용 의존은 그 팩을 굽지 않은 구성(배포)에 매니페스트가 없다. 다른 까닭(틀린 글)이거나 자동화 전용이 아니면 오류다.
                if ( listState[currentIndex]._bAutomationOnly == false || manifest.error().type() != ErrorType::NotFound )
                    return unexpected( manifest.error() );
                listState[currentIndex]._bMissing = true;
                continue;
            }
            const vector<ContentPackDependency> listDependency = manifest->getDependencies(); // 더하기가 목록을 옮길 수 있어 사본을 돈다
            list._listPack[currentIndex]._manifest             = std::move( *manifest );
            for ( const ContentPackDependency& dependency : listDependency )
            {
                (void)list.appendUnlisted( dependency._pack, dependency._bAutomationOnly, listState ); // 이미 있는 팩이면 더하지 않는다
            }
        }
        const expected<void> finished = list.finishLoad( listState );
        if ( finished.has_value() == false )
            return unexpected( finished.error() );
        return list;
    }
} // namespace sw
