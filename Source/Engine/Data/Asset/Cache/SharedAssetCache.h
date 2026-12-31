/**
 * @file SharedAssetCache.h
 * @brief 경로로 읽는 에셋 종류 하나를 나눠 주고 에셋 캐시 레지스트리에 보이는 캐시 템플릿입니다(스켈레톤 · 클립 · 본 LOD · 리그 · 스프라이트 클립 ·
 *        파쇄 · 소켓 · 알림 표 · 페어드 애니메이션 · 물리 에셋).
 * @details 표(`AssetLoadTable<SharedAssetLoadPolicy<에셋>>`)는 종류마다 캐시 객체가 들고, 캐시는 에셋 매니저의 레지스트리에 종류 이름으로 오릅니다(정적 창구 `request` · `load` 는
 *          그 이름으로 찾은 캐시의 표를 쓴다 — `SharedAssetCacheLookup`). Engine 종류는 매니저가 내장 캐시로 만들어 소유하고(`SW_SHARED_ASSET_CACHE`), GameFramework · 키트 · 게임 종류는
 *          그 모듈이 인스턴스화해 모듈 서브시스템이 소유하며 모듈 수명으로 오르내립니다(`SW_MODULE_SHARED_ASSET_CACHE`) — 예전 `GameDataCache<T>` 의 자리다. 멤버 정의는 이 헤더에 두지 않고
 *          `SharedAssetCacheSubsystem.h` 에 두며, 에셋 종류의 .cpp 하나가 그것을 포함해 명시적으로 인스턴스화합니다. 쓰는 쪽 헤더는
 *          `SW_DECLARE_SHARED_ASSET_CACHE( <그 이미지의 _EXTERN_TEMPLATE 매크로>, 에셋 );` 만 둡니다 — 한 종류의 표는 한 이미지에만 있습니다.
 *          다시 읽기는 쥔 객체를 바꾸지 않고 새 판을 넣는다. 스냅숏은 쥔 쪽의 `shared_ptr` 가, 다시 읽힌 판을 따라가기는 `SharedAssetRef` 가 맡습니다(세대 수로 옛 표를 들고 있지 않는다). 별칭(`using SkeletonCache = …`)은 두지 않고 쓰는 쪽이 `SharedAssetCache<Skeleton>` 으로 부릅니다(이름이 둘이면 찾기가 갈라집니다).
 *
 *          종류마다 다른 것(종류 이름 · 읽는 함수 · 메모리 태그)은 그 종류의 정의(`AssetTypeDesc` — 이름과 `AssetTypeLoader`) 한 벌에만 적습니다.
 *          인스턴스화 · 캐시 등록 · 종류 등록은 `SW_SHARED_ASSET_CACHE( id, 에셋, 정의 )`(Engine) 또는 `SW_MODULE_SHARED_ASSET_CACHE( id, 에셋, 내보내기, 정의 )`(모듈) 한 줄이고,
 *          그 줄이 `SW_ASSET_TYPE` 를 대신합니다 — 캐시의 종류 이름이 곧 정의의 이름이라 둘이 갈라질 수 없습니다. 로더가 빠지면 인스턴스화가 컴파일 오류로 멈춥니다.
 *
 *          비동기 로드의 표(진행 중 로드 묶기 · 값 표에 넣은 뒤 빼기)는 메시 캐시와 같은 정책 템플릿 `AssetLoadTable<정책>`(AssetLoadTable.h)입니다.
 *          종류 이름은 에셋 헤더의 종류 정의(`AssetType::kAssetType`) 이름이고, 등록 줄의 정의는 그 정의에 로더를 더한 것이다(이름이 다르면 인스턴스화가 멈춘다).
 *          캐시 껍데기는 `AssetCache<정책>`(AssetCache.h)에 넣지 않고 `AssetCacheBase` 를 직접 잇는다. 그 템플릿은 몸체를 헤더에 다 둔 동기 약한 참조 캐시이고,
 *          여기는 읽는 함수가 인스턴스화하는 .cpp 의 정의에만 있어 멤버를 한 이미지에서만 인스턴스화하며 비동기 핸들 · 판 사슬 · 다시 읽은 횟수를 낸다. 메시 · 프리팹 캐시와 겹치는 것은
 *          표로 넘기는 한 줄짜리 셋(`isCached` · `getCachedCount` · `clear`)뿐이라, 한 템플릿에 넣으면 이름만 하나고 `if constexpr` 로 갈린 형식 셋이 된다.
 *          `PrefabCache` · `UITextAssetCache` 는 같은 표를 강한 참조 정책(`AssetRetention::Strong`)으로 쓴다. `TextureCache` · `MaterialCache` 는 참조 횟수 표(`AssetRefCountTable<정책>`)다.
 *          개발 도구의 `AudioReloadAdapter` · `LocalizationReloadAdapter` 는 표가 없는 어댑터라 `AssetCacheBase` 구현으로 둡니다(데이터는 각 서브시스템이 쥔다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/Cache/AssetCacheBase.h"

namespace sw
{
    class AssetReadDigest;
    class Subscription;
    struct AssetTypeDesc;

    /** @brief 에셋 종류의 정의(`static constexpr AssetTypeDesc kType`)입니다. 인스턴스화하는 .cpp 의 캐시 등록 줄이 특수화합니다(`SharedAssetCacheSubsystem.h` 참고). */
    template <typename AssetType>
    struct SharedAssetCacheTraits;

    /** @brief 종류의 헤더가 `SW_DECLARE_SHARED_ASSET_CACHE` 로 캐시를 선언했으면 참입니다. 정의 줄(`SW_SHARED_ASSET_CACHE` · `SW_MODULE_SHARED_ASSET_CACHE`)이 단언한다. */
    template <typename AssetType>
    struct SharedAssetCacheDeclarationInfo
    {
        static constexpr bool kValue = false;
    };

    template <typename AssetType>
    class SharedAssetLoadOperation; // 정의는 SharedAssetLoadOperation.h — 핸들을 들거나 `request` 를 부르는 TU 가 읽는다
    template <typename TOperation>
    class AssetHandle;
    enum class TaskExecutionThread : uint8;
    template <typename TPolicy>
    class AssetLoadTable;
    template <typename TAsset>
    struct SharedAssetLoadPolicy;
    template <typename TAsset>
    class AssetReloadWatch;
    // 반환 형식만 쓰는 이름 — `load` 를 부르는 TU 가 SharedAssetRef.h 를 읽는다(종류 헤더 · 칸만 쓰는 TU 는 판 사슬 표를 끌지 않는다).
    template <typename T>
    class SharedAssetRef;
    template <typename ValueType>
    struct WeakInternVersion;

    /**
     * @struct SharedAssetCacheLookup
     * @brief 공유 캐시를 에셋 매니저에서 종류 이름으로 찾고 올리는 한 곳입니다. 템플릿 밖에 두어 모듈 이미지가 엔진 서비스 헤더를 끌지 않게 합니다.
     */
    struct SW_API SharedAssetCacheLookup
    {
        /** @brief 종류 이름 @p pTypeName 의 캐시입니다. 없으면(모듈이 서기 전 · 내려간 뒤의 접근) 오류를 남기고 멈춥니다. */
        [[nodiscard]] static AssetCacheBase& getCache( const utf8* pTypeName );
        /** @brief 종류 이름 @p pTypeName 의 캐시입니다. 없으면(매니저 · 모듈이 서기 전, 테스트가 캐시 없이 지은 객체) 알리지 않고 nullptr 입니다. */
        [[nodiscard]] static AssetCacheBase* findCache( const utf8* pTypeName );
        /**
         * @brief @p path 가 종류 @p type 의 파일이면 true 입니다(`SharedAssetCache::pinAsset`). 접미사 · 경로 규칙으로 가르고, 더 긴 접미사를 가진 다른 종류의 파일은 아니다.
         * @details 팩이 선언하는 종류도 접미사가 있으면 접미사로만 보고, 없으면 매니페스트에 묻는다. 접미사 없는 카탈로그(하우징 부품 · 작물 · 아이템)를 뺐을 때는
         *          컴포넌트가 가리켜도 미리 읽기가 바이트만 읽고 버려, 카탈로그와 그것이 쓰는 프리팹을 첫 사용이 게임 스레드에서 읽었다.
         */
        [[nodiscard]] static bool isPathOfType( string_view path, const AssetTypeDesc& type );
        /** @brief 모듈 캐시 @p cache 를 레지스트리에 올립니다(@p pReload 는 핫 리로드 함수 — 배포는 nullptr). 매니저가 없거나 이름이 겹치면 오류를 남기고 빈 구독입니다. */
        [[nodiscard]] static Subscription registerModuleCache( AssetCacheBase& cache, AssetCacheReloadFunction pReload );
        /** @brief 다시 읽기 판입니다. 공유 캐시나 메시 캐시가 다시 읽거나 새 캐시가 올라오면 오릅니다(`AssetManager::CacheRegistry::advanceReloadEpoch`). 매니저가 없으면 0 입니다. 워커에서 불러도 됩니다. */
        [[nodiscard]] static uint32 getReloadEpoch();
        /** @brief 다시 읽기 판을 올립니다. 캐시의 다시 읽은 횟수를 올린 뒤에 부릅니다. */
        static void advanceReloadEpoch();
        /** @brief 게임 스레드가 아니면 assert 합니다. 태스크 서브시스템이 서기 전(서비스 없는 테스트)에는 아무것도 하지 않습니다. */
        static void ensureMainThread();
    };

    /** @brief 공유 에셋 로드 핸들입니다(`SharedAssetCache<에셋>::request`). 핸들이 살아 있는 동안 준비된 에셋도 살아 있습니다. */
    template <typename AssetType>
    using SharedAssetHandle = AssetHandle<SharedAssetLoadOperation<AssetType>>;

    /**
     * @class SharedAssetCache
     * @brief 에셋 종류 하나의 공유 표를 들고 나눠 주며(`load`), 레지스트리에는 `AssetCacheBase` 로 보입니다. 에셋 매니저가 소유합니다.
     * @tparam AssetType 기본 생성 · 이동 대입이 되는 에셋 타입입니다.
     */
    template <typename AssetType>
    class SharedAssetCache final : public AssetCacheBase
    {
    public:
        /**
         * @brief 레지스트리의 종류 이름이자 계측 칸 이름입니다(`SharedAssetCacheLookup` · `AssetManager::getAssetCache<T>()` 가 찾는다).
         * @details 에셋 헤더의 종류 정의(`AssetType::kAssetType`) 이름 하나에서 나온다. 등록 줄의 정의가 다른 이름이면 인스턴스화가 멈춘다(`SharedAssetCacheType`).
         */
        static constexpr const utf8* kAssetTypeName = AssetType::kAssetType.getNameText();

        /** @brief 빈 표를 만들고 종류 이름의 계측 칸을 올립니다(`AssetCacheBase::Tracking::counted`). 정의는 `SharedAssetCacheSubsystem.h` 라 인스턴스화하는 .cpp 에만 있습니다. */
        SharedAssetCache();
        ~SharedAssetCache() override;
        SharedAssetCache( const SharedAssetCache& )            = delete;
        SharedAssetCache& operator=( const SharedAssetCache& ) = delete;

        /**
         * @brief 경로의 에셋 로드를 요청합니다. 표에 있으면 준비된 핸들, 없으면 워커가 읽습니다(엔진 태스크가 없으면 이 자리에서). 워커에서 불러도 됩니다.
         * @details 실패는 기억하지 않으므로 파일이 생기면 다음 요청이 읽습니다(오류는 읽는 함수가 남깁니다).
         */
        static SharedAssetHandle<AssetType> request( string_view path );
        /**
         * @brief 경로의 에셋을 다시 읽힌 판을 따라가는 참조로 나눠 받습니다. `request` 와 같은 로드 작업을 기다립니다(새 로드는 이 자리에서 읽는다). 읽을 수 없으면 빈 참조입니다. 워커에서 불러도 됩니다.
         * @details `shared_ptr<const T>` 로 저절로 바뀌지 않는다 — 받은 때의 판을 그대로 쥘 쪽(번호를 지어 둔 쪽 · 워커 일감 · 지역 값)은 `.snapshot()` 을 부른다.
         */
        static SharedAssetRef<AssetType> load( string_view path );
        /**
         * @brief `load` 와 같되 이 자리에서 읽은 값을 캐시가 쥐어 둡니다 — 쥔 쪽이 모두 놓아도 남고, 같은 경로를 다시 이 입구로 받을 때 읽은 파일이 그대로면 다시 읽지 않습니다. 게임 스레드에서 부릅니다.
         * @details 게임 인스턴스가 선언한 카탈로그(필수 데이터 · 게임 기능 범위)가 쓴다. 인스턴스가 다시 설 때마다 같은 파일을 읽고 검사하지 않게 한다(언리얼이 PIE 를 다시 시작해도
         *          에셋을 메모리에 두는 자리. 약한 표는 마지막 사용자가 놓으면 값을 버려 다시 설 때마다 읽었다).
         *          쥔 값은 내주기 전에 읽으며 기댄 파일(부모 · 덮어쓰기 층 포함)을 다시 대조한다(`AssetReadDigest::isCurrent`). 바뀌었으면 놓고 새로 읽는다.
         *          남이 쥐고 있어 읽지 않고 받은 값은 기댄 파일을 몰라 쥐지 않는다(`load` 와 같다). 쥔 것은 `clear` · `dropRetention` 이 놓는다.
         *          쥐어 둔 값을 받을 때는 읽는 함수가 돌지 않는다 — 읽는 함수가 파일 밖에 남기는 것은 빼지 않는 등록(선언 표에 이름 더하기)뿐이어야 한다.
         */
        static SharedAssetRef<AssetType> loadRetained( string_view path );
        /**
         * @brief 사용 중이면 새로 읽어 새 판으로 넣고 다시 읽은 횟수를 올립니다(틱 밖, 게임 스레드). 읽지 못하면 그대로이고 false 입니다.
         * @details `shared_ptr` 로 쥔 쪽은 옛 객체를 그대로 읽고, `SharedAssetRef` 로 쥔 쪽은 새 판을 본다. 지어 둔 것은 `AssetReloadWatch` 로 횟수를 보고 다시 짓는다.
         */
        [[nodiscard]] static bool reloadShared( string_view path );

        const utf8* getAssetTypeName() const override { return kAssetTypeName; }
        /** @brief 그 경로의 에셋을 누가 쥐고 있는지 반환합니다. */
        bool isCached( string_view relativePath ) const override;
        /** @brief 이 종류의 경로면 `request` 의 로드 작업(곧 에셋)을 토큰 겸 로드로 내줍니다(`AssetPin::_bWeak`). 아니면 빈 토큰입니다. */
        AssetPin pinAsset( string_view relativePath ) override;
        /** @brief 사용 중이면 다시 읽습니다(`reloadShared`). 아무도 쥐지 않으면 NotTracked, 읽지 못하면 이전 판을 지키고 Failed 입니다. */
        [[nodiscard]] ReloadResult reload( const AssetID& assetID );
        /** @brief 쥔 경로면 다시 읽습니다(합성 문맥이 바뀌었다 — `AssetCacheBase::reloadComposed`). */
        bool reloadComposed( string_view relativePath ) override;
        /** @brief 다시 읽기 정리가 남긴 옛 판을 프레임 경계에서 놓습니다(`AssetLoadTable::collectRetired`). */
        size_t collectRetiredVersions() override;
        /** @brief 이 캐시가 나눠 준 @p pAsset 의 판입니다(`SharedAssetRef` 가 받을 때 한 번 찾는다). 이 캐시에서 오지 않았거나 비었으면 nullptr 입니다. 워커에서 불러도 됩니다. */
        [[nodiscard]] static const WeakInternVersion<const AssetType>* findVersion( const AssetType* pAsset );
        /** @brief 지금 누가 쥔 에셋 수입니다. */
        size_t getCachedCount() const override;
        /** @brief 쥔 에셋마다 경로 · 객체 크기 · 쥔 쪽 수 한 줄입니다(`AssetCacheBase::collectMemoryEntries`). */
        void collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const override;
        /** @brief 표를 비웁니다. 쥔 쪽의 에셋은 그대로이고, 다음 요청은 파일을 새로 읽습니다. 쥐어 둔 값(`loadRetained`)도 놓습니다. */
        void clear() override;
        /** @brief 쥐어 둔 값(`loadRetained`)을 모두 놓습니다 — 낡았을 수 있다(다시 읽기 · 도메인 떼기 · 합성 문맥이 바뀜). 쥔 쪽이 있는 값은 그대로 찾힙니다. */
        void dropRetention() override;

    private:
        friend class SharedAssetLoadOperation<AssetType>;
        friend class AssetReloadWatch<AssetType>; // 횟수는 감시만 읽는다 — 쓰는 쪽이 "본 횟수" 칸과 대조를 손으로 적지 않게 한다

        /** @brief 이 표에서 다시 읽은(또는 떼어 낸) 횟수입니다. 쓰는 쪽은 `AssetReloadWatch` 로 보고 값이 바뀌면 자기가 지은 것을 다시 짓습니다. */
        static uint32 getReloadCount();

        /** @brief 이 종류의 표 형식입니다(`AssetLoadTable` — 메시 캐시와 같은 진행 중 로드 묶기). */
        using Table = AssetLoadTable<SharedAssetLoadPolicy<AssetType>>;

        /** @brief 레지스트리에서 `kAssetTypeName` 으로 찾은 @p cache 를 이 종류의 캐시로 봅니다. 종류 이름은 레지스트리에서 겹치지 않으므로(목록이 거절한다) 그 이름의 캐시는 이 형식이다. */
        static SharedAssetCache& toSharedCache( AssetCacheBase& cache ) { return static_cast<SharedAssetCache&>( cache ); }
        /** @brief @p table 의 @p path 를 다시 읽어 떼어 냅니다(`reloadShared` · `reload` 의 본문). */
        [[nodiscard]] static bool reloadIn( Table& table, string_view path );
        /** @brief `request` 와 `load` 의 본문입니다. 새 로드를 @p placement 에서 시작합니다(동기 API 는 이 자리에서 읽는다 — `TaskExecutionThread`). */
        static SharedAssetHandle<AssetType> requestWith( string_view path, TaskExecutionThread placement );
        /** @brief 로드 단계 본문입니다. 종류의 읽는 함수로 읽어 표에 넣습니다(메모리 태그를 겁니다). */
        [[nodiscard]] static bool loadIntoTable( string_view path, shared_ptr<const AssetType>& outAsset );
        /** @brief `load` 의 요청을 읽기 기록으로 감쌉니다. 이 자리에서 읽었으면 읽은 파일이 @p outReadDigest 에 담기고, 표의 값을 그대로 받았으면 비어 있습니다. */
        static shared_ptr<const AssetType> loadRecorded( string_view path, AssetReadDigest& outReadDigest );

        unique_ptr<Table> _pTable; ///< 이 종류의 공유 표와 쥐어 둔 값(`loadRetained`). 정의가 `SharedAssetCacheSubsystem.h` 에만 있어 포인터로 든다
    };

    /**
     * @class AssetReloadWatch
     * @brief 에셋 종류 @p TAsset 의 공유 캐시 다시 읽기 횟수를 기억합니다. 처음 값은 0 이라 아직 받지 않은 쪽은 다시 읽은 적이 있으면 낡음으로 봅니다.
     *
     * @details 에셋 종류가 칸의 형식에 들어 있어 다른 종류의 횟수와 대조할 수 없고, 대조와 갱신이 한 곳이라 갱신을 빠뜨려 매 틱 다시 짓는 일이 없습니다.
     *          캐시의 횟수(`SharedAssetCache::getReloadCount`)는 비공개이고 이 형식만 읽는다(friend) — 손 대조 칸(`_seen…ReloadCount`)을 형식으로 막는다.
     *          여러 캐시의 판을 굽기 키에 넣는 자리도 감시를 종류마다 두고 본 값(`getSeenCount`)을 섞는다. 저장 구분(`AssetWriter::isChangedOnDisk`)은 이 형식의 일이 아닙니다.
     *          언리얼 `FCoreUObjectDelegates::OnObjectPropertyChanged` · Godot `Resource::changed` 는 구독이고 여기는 틱에서 묻는 쪽이다 — 다시 읽기는 표에서 떼어 낼 뿐 쥔 객체를 바꾸지 않으므로 쥔 쪽이 틱에서 물어 다시 받으면 된다(기억에 의존).
     */
    template <typename TAsset>
    class AssetReloadWatch
    {
    public:
        /** @brief 지금의 횟수를 봤다고 적습니다(에셋을 받을 때 — 받기 전에 적어야 받는 도중의 다시 읽기를 놓치지 않는다). */
        void markSeen()
        {
            _seenEpoch = SharedAssetCacheLookup::getReloadEpoch(); // 판을 횟수보다 먼저 읽는다 — 사이에 다시 읽히면 판이 낡아 다음에 횟수를 다시 본다
            _seenCount = SharedAssetCache<TAsset>::getReloadCount();
        }
        /**
         * @brief 마지막으로 본 뒤에 다시 읽혔으면 true 입니다. 본 횟수는 적지 않습니다(다시 받는 함수가 `markSeen` 을 부른다).
         * @details 다시 읽기 판(`SharedAssetCacheLookup::getReloadEpoch`)이 그대로면 캐시를 찾지 않는다. 컴포넌트 틱이 캐릭터마다 여러 번 묻는데, 횟수는 레지스트리에서 이름으로 찾은 캐시에 있다.
         *          판만 오르고 이 종류의 횟수가 그대로면(다른 종류의 다시 읽기) 판을 적는다 — 적지 않으면 그 뒤로 영영 물을 때마다 캐시를 찾는다.
         */
        [[nodiscard]] bool isStale() const
        {
            const uint32 epoch = SharedAssetCacheLookup::getReloadEpoch();
            if ( epoch == _seenEpoch )
                return false;
            if ( _seenCount != SharedAssetCache<TAsset>::getReloadCount() )
                return true;
            _seenEpoch = epoch;
            return false;
        }
        /** @brief 마지막으로 본 뒤에 다시 읽혔으면 지금 횟수를 적고 true 입니다(true 는 다시 읽힐 때마다 한 번). */
        [[nodiscard]] bool takeChanged()
        {
            const uint32 epoch = SharedAssetCacheLookup::getReloadEpoch();
            if ( epoch == _seenEpoch )
                return false;
            _seenEpoch         = epoch;
            const uint32 count = SharedAssetCache<TAsset>::getReloadCount();
            if ( count == _seenCount )
                return false;
            _seenCount = count;
            return true;
        }
        /** @brief 마지막으로 본 횟수입니다 — 지은 결과의 키(굽기 키)에 판으로 섞는다. 낡음 판정은 `isStale` · `takeChanged` 가 한다. */
        [[nodiscard]] uint32 getSeenCount() const { return _seenCount; }

    private:
        uint32         _seenCount{ 0 };
        mutable uint32 _seenEpoch{ 0 }; ///< 횟수를 마지막으로 대조한 판 — 쥔 쪽 하나만 묻는다
    };
} // namespace sw

/**
 * @brief 종류 @p AssetType 의 캐시를 그 종류의 헤더에서 선언합니다(`namespace sw` 안). 인스턴스화는 한 이미지의 .cpp 정의 줄이 한다 — 쓰는 TU 가 몸체 없이 부르면
 *        `-Werror=undefined-func-template` 로 지므로(플랫폼마다 include 닫힘이 달라 한쪽에서만 나온다) 정의 줄이 이 선언을 단언한다.
 * @param ExternMacro 그 이미지의 `_EXTERN_TEMPLATE` 매크로(게임처럼 내보내지 않으면 빈 칸)
 */
#define SW_DECLARE_SHARED_ASSET_CACHE( ExternMacro, AssetType ) \
    template <>                                                 \
    struct SharedAssetCacheDeclarationInfo<AssetType>           \
    {                                                           \
        static constexpr bool kValue = true;                    \
    };                                                          \
    extern template class ExternMacro SharedAssetCache<AssetType>
