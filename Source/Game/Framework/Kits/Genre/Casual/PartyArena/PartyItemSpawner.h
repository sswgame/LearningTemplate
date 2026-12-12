/**
 * @file PartyItemSpawner.h
 * @brief 파티 미니 게임의 무작위 아이템을 생성합니다. 간격 · 종류(가중치) · 동시 상한은 공통 스폰 감독(`SpawnDirector` 간격 방식)이 정하고, 이 스포너는 원판 위 위치를 굴려 놓고, 수명이 지나면 치우며, 가까이 온 사람이 줍습니다.
 * @details 아이템이 무엇을 하는지는 모른다. 아이템은 공통 `ItemCatalog` 에 있고, 효과 이름은 `PartyItem` 조각(`PartyItemFragment::_effect`), 수치는 아이템의 `<Stats>` 다.
 *          미니 게임이 읽는다(트램펄린 아레나는 `SuperBounce`, `Heavy`, `Shield` 를 쓴다). 이 카탈로그는 나오는 아이템과 가중치만 둔다.
 *          같은 시드와 같은 걸음이면 같은 위치에 같은 아이템이 나온다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/Reference/CatalogKey.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"
#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <utility>

namespace sw
{
    class Archive;
    class XMLNode;
    struct ItemDef;

    /**
     * @brief 파티 아이템의 아이템 조각입니다(`<Item id="anvil"><Stats duration="8" knockbackTaken="0.5"/><PartyItem effect="Heavy"/></Item>`, 공통 `ItemCatalog`).
     * @details 효과의 수치는 아이템의 `<Stats>`(`ItemDef::_stats`)다. 언리얼 Lyra 아이템 조각 자리다.
     */
    REFLECT()
    struct SW_KIT_API PartyItemFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "PartyItem";

        PROPERTY( Required )
        hashed_string _effect{}; ///< 미니 게임이 읽는 효과 이름이다
    };

    /** @brief `<Spawn item="spring" weight="3"/>` 하나입니다. 읽으면 스폰 표 항목이 된다. 아이템은 `PartyItem` 조각이 붙은 공통 아이템이다(다른 파일이라 무대를 열 때 본다). */
    REFLECT()
    struct PartyItemSpawnEntry
    {
        REFLECT_BODY();

        PROPERTY( Name = "item", Required )
        CatalogKey<ItemDef> _itemID{};
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 아이템이 나오는 규칙입니다. 간격 · 상한은 `initialize` 가 스폰 표(`SpawnTable` 간격 방식)에 옮긴다. */
    REFLECT()
    struct PartyItemSpawnRules
    {
        REFLECT_BODY();

        float3 _center{};
        PROPERTY( Min = 0.0, Units = s )
        Duration _minIntervalSeconds{ Duration::fromSeconds( 4 ) };
        PROPERTY( Min = "_minIntervalSeconds", Units = s )
        Duration _maxIntervalSeconds{ Duration::fromSeconds( 8 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _lifetimeSeconds{ Duration::fromSeconds( 10 ) }; ///< 0 이면 주울 때까지 남는다
        PROPERTY( Name = "radius", Min = 0.0 )
        float32 _spawnRadius{ 6.0f }; ///< 가운데에서 이 반지름의 원판 안에 고르게 나온다
        PROPERTY( Min = 0.0 )
        float32 _height{ 1.5f }; ///< 아이템이 놓이는 높이
        PROPERTY( Min = 1 )
        int32 _maxActive{ 2 };
    };
} // namespace sw

namespace sw
{
    /** @brief 놓여 있는 아이템 하나입니다. */
    struct PartyItemInstance
    {
        float3        _position{};
        hashed_string _itemID{};
        float32       _age{ 0.0f };
        uint32        _spawnID{ 0 }; ///< 감독(`SpawnDirector`)이 나눠 준 번호이다(0 은 놓이지 않은 것)
    };
} // namespace sw

namespace sw
{
    /** @brief 아이템에 일어난 일을 알리는 이벤트입니다. */
    struct PartyItemEvent
    {
        enum class Kind : uint8
        {
            Spawned = 0,
            Expired ///< 아무도 줍지 않아 사라졌다(주운 것은 줍는 쪽이 안다)
        };
        float3        _position{}; ///< 놓인 자리
        hashed_string _itemID{};
        uint32        _spawnID{ 0 };
        Kind          _kind{ Kind::Spawned };
    };
} // namespace sw

namespace sw
{
    /**
     * @class PartyItemSpawner
     * @brief `<PartyItems minIntervalSeconds="4" maxIntervalSeconds="8" lifetimeSeconds="10" radius="6" height="1.5" maxActive="2"><Spawn item="spring" weight="3"/><Spawn item="anvil" weight="2"/></PartyItems>` 를 읽습니다.
     * @details 아이템의 효과 · 수치는 공통 `ItemCatalog` 의 `PartyItem` 조각과 `<Stats>` 다. 한 아이템을 두 번 적으면 오류이고 뒤의 줄을 넣지 않는다.
     */
    class SW_KIT_API PartyItemSpawner : public XMLCatalog<PartyItemSpawner>
    {
        friend class XMLCatalog<PartyItemSpawner>;

    public:
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<PartyItemSpawner>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".partyitems.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `PartyItemSpawner.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDef kAssetType{ "PartyItemSpawner", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        PartyItemSpawner();

        /**
         * @brief 규칙과 시드를 정하고 놓인 아이템을 비웁니다(정의는 남깁니다). 첫 아이템은 최소 간격 뒤에 나옵니다.
         * @details 감독은 시드를, 위치 난수는 시드에서 가른 씨앗(`deriveSeed`)을 쓴다. 나오는 아이템은 이 앞에 다 채운다(감독이 여기서 항목 수를 센다).
         * @return 설정이 `PROPERTY( Min )` 범위 안이면 true 입니다. 밖이면 오류를 남기고 false 이며 상태를 바꾸지 않습니다(값을 조용히 맞추지 않는다).
         */
        [[nodiscard]] bool initialize( const PartyItemSpawnRules& settings, uint32 seed );
        /** @brief 나오는 아이템을 더하고 표의 인덱스를 돌려줍니다. 이미 있는 아이템이면 가중치를 바꿉니다. 빈 id 는 오류입니다. `initialize` 앞에 부릅니다. */
        [[nodiscard]] expected<int32> addEntry( const hashed_string& itemID, float32 weight );

        void update( GameSeconds frameTime );
        /** @brief @p position 에서 @p radius 안의 가장 가까운 아이템을 줍습니다. 없으면 false 를 반환합니다. */
        [[nodiscard]] bool tryPickUp( const float3& position, float32 radius, PartyItemInstance& outItem );
        void               pollEvents( vector<PartyItemEvent>& outListEvent );

        /**
         * @brief 놓인 아이템(위치, 정의 id, 나이, 스폰 번호), 위치 난수, 감독 상태를 씁니다. 정의와 규칙은 저장하지 않고, 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 모르는 아이템 id, 음수 나이, 감독이 살아 있다고 아는 번호와 어긋난 목록, 상한을 넘는 수이거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief @p itemID 가 나오는 아이템이면 true 입니다. */
        bool                             hasItem( const hashed_string& itemID ) const { return _spawn._table.findEntry( itemID ) != nullptr; }
        const vector<SpawnEntryDef>&     getEntries() const { return _spawn._table.getEntries(); }
        const vector<PartyItemInstance>& getInstances() const { return _listInstance; }
        const PartyItemSpawnRules&       getSettings() const { return _settings; }
        float32                          getSpawnTimer() const { return _spawn._director.getIntervalRemaining(); }

    private:
        /**
         * @brief 표와 그 표를 빌려 쓰는 감독 한 벌입니다. 스포너는 아레나 열기(`= *_pItems`) · 무대 이동 · 상태 읽기 사본(`readAtomic`)으로 복사 · 이동되므로
         *        특수 멤버가 감독을 새 표에 다시 묶는다. 기본 복사였다면 감독이 원본 표(사본이면 사라진 것)를 읽는다.
         */
        struct OwnedSpawnDirector
        {
            SpawnTable    _table{};
            SpawnDirector _director{};

            // 스포너의 암시 복사 · 이동은 쓰는 쪽 모듈(테스트의 `readAtomic`)에서 만들어지므로 헤더에 둔다.
            OwnedSpawnDirector() = default;
            OwnedSpawnDirector( const OwnedSpawnDirector& other )
                : _table{ other._table }
                , _director{ other._director }
            {
                _director.rebindTable( _table );
            }
            OwnedSpawnDirector( OwnedSpawnDirector&& other ) noexcept
                : _table{ std::move( other._table ) }
                , _director{ std::move( other._director ) }
            {
                _director.rebindTable( _table );
            }
            OwnedSpawnDirector& operator=( const OwnedSpawnDirector& other )
            {
                _table    = other._table;
                _director = other._director;
                _director.rebindTable( _table );
                return *this;
            }
            OwnedSpawnDirector& operator=( OwnedSpawnDirector&& other ) noexcept
            {
                _table    = std::move( other._table );
                _director = std::move( other._director );
                _director.rebindTable( _table );
                return *this;
            }
            ~OwnedSpawnDirector() = default;
        };

        static constexpr const utf8* kXMLRootName = "PartyItems"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadSpawn( const XMLNode& node, ValidationContext& context );
        void                         place( const SpawnEvent& spawned );

    private:
        OwnedSpawnDirector                 _spawn;
        vector<PartyItemInstance>          _listInstance;
        NotificationBuffer<PartyItemEvent> _eventBuffer;
        PartyItemSpawnRules                _settings;
        GameRandom                         _placementRandom; ///< 위치만 굴린다(종류 · 간격은 감독의 난수)
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<PartyItemSpawner>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, PartyItemSpawner );
} // namespace sw
