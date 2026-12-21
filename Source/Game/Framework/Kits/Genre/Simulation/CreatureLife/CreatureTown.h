/**
 * @file CreatureTown.h
 * @brief 생물과 함께 만드는 마을을 구현합니다. 셀 격자의 오브젝트, 서식지 맞추기(회전 허용), 시간대와 날씨에 따른 방문(결정적), 호감도와 부탁, 능력으로 세계 편집, 집 배정, 매력도를 다룹니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureLifeCatalog.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct HabitatDef;

    class Archive;
    class Inventory;
    class QuestLog;
    class ReputationState;
} // namespace sw

namespace sw
{
    /** @brief 대화와 선물의 결과입니다. */
    ENUM()
    enum class CreatureInteractResult : uint8
    {
        Ok = 0,
        UnknownCreature, ///< 마을에 살지 않는다
        AlreadyToday,    ///< 오늘 이미 했다(하루 한 번)
        MissingItem      ///< 줄 아이템이 없다
    };

    /** @brief 부탁 받기의 결과입니다. */
    ENUM()
    enum class CreatureRequestResult : uint8
    {
        Ok = 0,
        UnknownCreature,
        NotOffered,    ///< 그 생물이 하는 부탁이 아니다
        AlreadyActive, ///< 이미 받았다
        Unavailable    ///< 퀘스트 조건(선행, 호감도 단계, 반복)이 맞지 않는다
    };

    /** @brief 능력 쓰기의 결과입니다. */
    ENUM()
    enum class CreatureAbilityResult : uint8
    {
        Ok = 0,
        UnknownCreature,
        NotKnown,   ///< 그 생물의 능력이 아니다
        NoUsesLeft, ///< 오늘 쓸 수 있는 횟수를 다 썼다
        OutOfBounds,
        NoRule,    ///< 그 셀의 오브젝트에 맞는 규칙이 없다(물 위에 나무 심기)
        LandTaken, ///< 그 셀의 공유 땅을 다른 키트가 쓴다
        BagFull    ///< 산출물이 가방에 다 들어가지 않는다(횟수 · 셀을 쓰지 않는다)
    };

    /** @brief 집 배정의 결과입니다. */
    ENUM()
    enum class CreatureHouseResult : uint8
    {
        Ok = 0,
        UnknownCreature,
        UnknownHouse,
        HouseFull
    };

    /** @brief 격자 위에 생긴 서식지 하나입니다. */
    struct HabitatInstance
    {
        static constexpr uint32 kNoHabitat = 0; ///< 서식지 번호 없음. 번호는 1 부터 나간다

        hashed_string _habitatID{};
        vector<int32> _listTile{};       ///< 차지한 타일이다(y x width + x)
        int2          _origin{};         ///< 회전한 패턴의 왼쪽 아래 셀
        uint32        _id{ kNoHabitat }; ///< 사라질 때까지 같은 번호이다(생물이 가리킨다)
        int32         _rotation{ 0 };    ///< 0..3 범위이며 90° 단위이다
    };

    /** @brief `CreatureTown::setObjects` 에 넘기는 셀 하나와 놓을 오브젝트입니다(빈 id 는 비우기). */
    struct CreatureObjectCell
    {
        hashed_string _object{};
        int32         _x{ 0 };
        int32         _y{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 마을에 사는 생물 하나입니다. */
    REFLECT()
    struct TownCreature
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _speciesID{};
        PROPERTY( Min = 0 )
        vector<int32> _listAbilityUse{}; ///< 종의 `_listAbility` 와 같은 순서이며 오늘 쓴 횟수이다(음수는 하루 횟수를 늘린다)
        PROPERTY()
        uint32 _habitat{ HabitatInstance::kNoHabitat }; ///< 머무는 서식지 번호이다(`HabitatInstance::_id` 이며 사라졌으면 `kNoHabitat`)
        PROPERTY()
        int32 _house{ constant::invalid_index::kInt32 }; ///< 사는 집의 index 이다(없으면 -1 — 집과의 짝은 마을의 `isEveryLinkValid` 가 본다)
        PROPERTY( Min = -1 )
        int32 _lastTalkDay{ constant::invalid_index::kInt32 };
        PROPERTY( Min = -1 )
        int32 _lastGiftDay{ constant::invalid_index::kInt32 };
        PROPERTY( Min = 0 )
        int32 _arrivalDay{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 생물이 사는 집 하나입니다. */
    REFLECT()
    struct CreatureHouse
    {
        REFLECT_BODY();

        PROPERTY()
        vector<hashed_string> _listResident{}; ///< 사는 생물이다(종 id)
        PROPERTY()
        int2 _tile{};
        PROPERTY( Min = 1 )
        int32 _capacity{ 1 };
    };
} // namespace sw

namespace sw
{
    /** @brief `CreatureTownEvent` 의 종류입니다(`CreatureTownEvent::Kind`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class CreatureTownEventKind : uint8
    {
        HabitatFormed = 0, ///< `_id` 는 서식지 id, `_habitat` 은 서식지 번호이다
        HabitatLost,
        CreatureArrived,       ///< `_id` 는 종, `_habitat` 은 서식지 번호이다
        FriendshipTierChanged, ///< `_id` 는 종, `_detail` 은 새 단계, `_value` 는 호감도이다
        RequestCompleted,      ///< `_id` 는 종, `_detail` 은 퀘스트이다
        AbilityUsed,           ///< `_id` 는 종, `_detail` 은 얻은 아이템(없으면 비어 있다), `_value` 는 셀이다
        AppealTierChanged,     ///< `_detail` 은 새 단계, `_value` 는 단계 번호이다
        Count
    };

    /** @brief 마을에서 일어난 일을 알리는 이벤트입니다. */
    struct CreatureTownEvent
    {
        using Kind = CreatureTownEventKind; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `CreatureTownEventKind` 이다
        hashed_string    _id{};
        hashed_string    _detail{};
        int32            _value{ 0 }; ///< 호감도 · 셀 · 단계 번호(서식지 번호는 `_habitat`)
        Kind             _kind{ Kind::HabitatFormed };
        optional<uint32> _habitat{}; ///< 서식지 번호(`HabitatInstance::_id`). 서식지와 상관없는 일은 없음
    };
} // namespace sw

namespace sw
{
    /**
     * @class CreatureTown
     * @brief 포코피아와 문스톤 아일랜드 류의 생활 규칙을 구현합니다.
     * @details 서식지는 셀이 바뀔 때마다 처음부터 다시 맞춘다. 차지하는 셀이 많은 레시피부터, 아래 줄에서 위 줄, 왼쪽에서 오른쪽, 회전 0에서 3 순서로 맞추며
     *          이미 다른 서식지가 차지한 셀은 쓰지 않는다(결정적). 전과 같은 레시피, 위치, 회전이면 같은 서식지로 보고(번호와 사는 생물을 유지한다),
     *          없어진 서식지의 생물은 좋아하는 다른 서식지에 자리가 있으면 옮겨 간다.
     *          방문은 `attractVisitorsAt` 를 시마다 호출하면 처리한다. 자리가 남은 서식지마다, 그 서식지를 좋아하고 지금 시간대와 날씨에 오는 종(아직 마을에 없는 종)이
     *          `chance` 확률로 찾아온다. 확률은 (날, 시, 종, 서식지 위치, 시드)의 해시이므로 같은 시를 두 번 호출해도 같은 답이 나온다(두 번째는 아무 일도 일어나지 않는다).
     *          호감도는 빌린 기반 `ReputationState` 의 세력 하나(`creature.<종 id>`)가 생물 하나에 해당한다(감쇠는 공유 상태의 주인이 날이 넘어갈 때 처리한다). 대화와 선물은 각각 하루 한 번이고, 부탁(기반 `QuestLog`)을 끝내면 오른다.
     *          부탁 일지와 시계는 빌려 쓴다. 마을은 일지 이벤트를 꺼내지 않고 받은 부탁의 상태만 본다(이벤트는 게임 화면과 다른 키트가 쓴다). 날은 빌린 시계의 날이다.
     *          부탁 목표는 `Deliver`(아이템)와 `Habitat`(그 서식지 수)이고, 퀘스트 레벨 조건은 호감도 단계 번호로 판단한다.
     *          카탈로그는 빌려 쓰므로 마을보다 오래 살아야 한다.
     */
    REFLECT( Abstract )
    class SW_KIT_API CreatureTown
    {
    public:
        REFLECT_BODY();

        static constexpr FormatDesc kStateFormat{ "CTWN" };

        /**
         * @brief 크기를 정하고 모든 셀을 비운 마을을 만듭니다. 규칙 수치는 @p catalog 의 `<Rules>` 에서만 받는다(감사 K-4). 평판, 부탁 일지, 시계를 빌립니다.
         * @param reputation 호감도(세력 `creature.<종 id>`)를 쌓을 플레이어 평판, @p questLog 부탁 일지, @p clock 날을 셀 시계 — 빌려 쓰며 마을보다 오래 살아야 한다.
         * @return @p width 나 @p height 가 1 미만이면 오류를 남기고 nullopt 입니다(조용히 1 로 맞추지 않습니다).
         */
        [[nodiscard]] static optional<CreatureTown> make( const CreatureLifeCatalog& catalog, ReputationState& reputation, QuestLog& questLog, const WorldClock& clock, int32 width, int32 height );

        /**
         * @brief 공유 땅을 빌립니다. 마을 셀 (0, 0) 이 땅 셀 @p origin 에 해당합니다. 이미 놓인 오브젝트의 셀을 얻고, 그 뒤로는 오브젝트를 놓을 때 얻고 비우면 반납합니다.
         * @return 이미 놓인 셀 하나라도 남의 땅이면 false 이며 땅을 묶지 않는다.
         */
        [[nodiscard]] bool claimLand( LandRegistry& land, const int2& origin );
        /** @brief 셀에 오브젝트를 놓고(빈 id 는 비우기) 서식지를 다시 맞춥니다. 밖이거나 그 셀의 공유 땅이 남의 것이면 false 를 반환하고 상태는 그대로입니다. */
        bool setObject( int32 x, int32 y, const hashed_string& object );
        /**
         * @brief 칸 여럿에 오브젝트를 놓고 서식지는 끝에 한 번만 맞춥니다(칸마다 맞추면 중간 모양이 서식지 생김 · 사라짐 알림과 번호를 쓴다).
         * @param outListRefused 놓지 못한 칸의 @p listCell 안 번호입니다(앞 내용은 비운다). `setObject` 와 같은 까닭으로 거절한다.
         */
        void setObjects( const vector<CreatureObjectCell>& listCell, vector<size_t>& outListRefused );
        /** @brief `setObject` 가 이 셀에 @p object 를 받는지 반환합니다. 마을 안이고, 같은 오브젝트 · 비우기이거나 그 셀의 공유 땅을 쓸 수 있어야 합니다. 값을 치르고 놓는 쪽이 치르기 전에 봅니다. */
        [[nodiscard]] bool canSetObject( int32 x, int32 y, const hashed_string& object ) const;
        /** @brief 날, 시, 시간대, 날씨로 이번 시의 방문을 굴리고, 찾아온 수를 반환합니다. */
        int32 attractVisitorsAt( int32 day, int32 hour, DayPhase phase, const hashed_string& weatherID );

        CreatureInteractResult talkTo( const hashed_string& speciesID );
        /** @brief @p inventory 에서 하나를 빼서 줍니다. 좋아하는 선물, 음식, 그 밖의 아이템에 따라 점수가 다릅니다. */
        CreatureInteractResult giveGift( const hashed_string& speciesID, const hashed_string& itemID, Inventory& inventory );
        CreatureRequestResult  startRequest( const hashed_string& speciesID, const hashed_string& questID );
        /**
         * @brief 이 마을이 받은 부탁의 `Deliver` 목표에 아이템을 하나씩 건넵니다. 목표가 센 개수만 @p inventory 에서 빼고, 하나는 부탁 하나만 센다.
         * @return 건넨 개수이다(0 이면 아무것도 빼지 않았다).
         */
        int32 deliverItem( const hashed_string& itemID, int32 count, Inventory& inventory );
        /** @brief 능력으로 셀을 바꿉니다. 얻은 아이템은 @p yieldInventory 에 넣습니다. */
        CreatureAbilityResult useAbility( const hashed_string& speciesID, const hashed_string& abilityID, int32 x, int32 y, Inventory& yieldInventory );

        /** @brief 빈 셀에 집을 짓고 집 index 를 반환합니다. 밖이거나 셀이 차 있거나 공유 땅이 남의 것이면 비어 있습니다. */
        optional<int32>     placeHouse( int32 x, int32 y, int32 capacity );
        CreatureHouseResult assignHouse( const hashed_string& speciesID, int32 houseIndex );
        /** @brief 집 없는 생물을 온 순서대로, 자리가 남은 가장 가까운 집(서식지 기준 맨해튼 거리이며 같으면 앞 집)에 넣고, 넣은 수를 반환합니다. */
        int32 assignHomeless();

        /** @brief 하루를 넘깁니다. 능력 횟수를 되돌리고 매력도를 다시 봅니다(우정 감쇠는 공유 평판의 주인이 한다, 대화와 선물은 시계의 날로 하루 한 번입니다). 디렉터가 시계의 날 넘김에 맞춰 호출합니다. */
        void advanceDay();
        void pollEvents( vector<CreatureTownEvent>& outListEvent );
        /**
         * @brief 셀, 서식지(번호 포함), 생물, 집, 받은 부탁을 씁니다(핫 리로드와 세이브용). 평판, 부탁 일지, 시계는 빌린 것이라 저장하지 않습니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 마을 크기가 다르거나, 없는 종 · 서식지 · 집, 겹친 항목, 범위 밖 값이 있거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다(카탈로그, 일지, 시계는 생성자에서 받은 것을 씁니다).
         */
        SW_DECLARE_STATE_IO();

        const hashed_string*           findObject( int32 x, int32 y ) const;
        const TownCreature*            findCreature( const hashed_string& speciesID ) const;
        const HabitatInstance*         findHabitat( uint32 habitatInstanceID ) const;
        const vector<TownCreature>&    getCreatures() const { return _listCreature; }
        const vector<HabitatInstance>& getHabitats() const { return _listHabitat; }
        const vector<CreatureHouse>&   getHouses() const { return _listHouse; }
        /** @brief 그 레시피의 서식지 수를 반환합니다. */
        int32 countHabitats( const hashed_string& habitatID ) const;
        /** @brief 서식지에 머무는 생물 수를 반환합니다. */
        int32 countResidents( uint32 habitatInstanceID ) const;
        /** @brief 오늘 남은 능력 횟수를 반환합니다. 모르면 0 입니다. */
        int32         countAbilityUsesLeft( const hashed_string& speciesID, const hashed_string& abilityID ) const;
        int32         getFriendship( const hashed_string& speciesID ) const;
        hashed_string getFriendshipTier( const hashed_string& speciesID ) const;
        /** @brief 사는 생물의 호감도 평균을 반환합니다(없으면 0). */
        float32 computeAverageFriendship() const;
        /** @brief 매력도 점수를 반환합니다(서식지 종류 수, 생물 수, 호감도 평균을 반영합니다). */
        float32 computeAppealScore() const;
        /** @brief 매력도 단계 번호를 반환합니다(단계가 없으면 -1). */
        int32         getAppealTierIndex() const { return _appealTier; }
        hashed_string getAppealTierName() const;
        /** @brief 빌린 시계의 날을 반환합니다. */
        int32 getDay() const;
        int32 getWidth() const { return _topology._width; }
        int32 getHeight() const { return _topology._height; }

    private:
        CreatureTown( const CreatureLifeCatalog& catalog, ReputationState& reputation, QuestLog& questLog, const WorldClock& clock, int32 width, int32 height );

        enum class PlaceResult : uint8
        {
            Refused,
            Unchanged,
            Changed
        };
        /** @brief 서식지를 다시 맞추지 않고 셀만 놓습니다(`setObject` · `setObjects` 의 몸). */
        PlaceResult placeObject( int32 x, int32 y, const hashed_string& object );
        /** @brief 처음부터 다시 맞추고, 전 결과와 비교해 생기거나 없어진 서식지를 알립니다. */
        void refreshHabitats();
        /** @brief 패턴을 그 위치와 회전에 맞춰 봅니다. 맞으면 차지할 타일을 @p outListTile 에 적습니다. */
        bool                          matchesAt( const HabitatDef& habitat, int32 rotation, int32 originX, int32 originY, const vector<uint8>& listClaimed,
                                                 vector<int32>& outListTile ) const;
        [[nodiscard]] optional<int32> findCreatureIndex( const hashed_string& speciesID ) const;
        bool                          hasRoom( const HabitatInstance& instance ) const;
        void                          notifyHabitatObjectives();
        /** @brief 호감도를 바꾸고 단계가 바뀌었으면 알립니다(빌린 평판의 이벤트는 꺼내지 않고, 앞뒤 단계를 비교합니다). */
        void changeFriendship( const hashed_string& speciesID, int32 delta );
        /** @brief 받은 부탁 중 끝난 것에 보상하고 목록에서 뺍니다(실패와 포기는 보상 없이 뺍니다). 일지 이벤트는 꺼내지 않습니다. */
        void collectCompletedRequests();
        /** @brief 부탁 @p questID 를 하는(마을에 사는) 생물에게 호감도를 줍니다. 준 생물이 있으면 true 를 반환합니다. */
        bool rewardRequest( const hashed_string& questID );
        void updateAppealTier();
        int2 computeCreatureAnchor( const TownCreature& creature ) const;
        bool isBlockingObject( const hashed_string& object ) const;
        /** @brief 읽은 서식지, 생물, 집, 부탁이 서로와 카탈로그에 맞는지 반환합니다. `readState` 가 사본에 부릅니다. */
        [[nodiscard]] bool isEveryLinkValid() const;

    private:
        PROPERTY( CustomState )
        vector<hashed_string> _listObject; ///< 셀마다의 오브젝트 id 이다(`_topology` 의 타일 번호). 빈 id 는 빈 셀이다
        PROPERTY( CustomState )
        vector<HabitatInstance> _listHabitat;
        PROPERTY( RuntimeState )
        vector<TownCreature> _listCreature{}; ///< 온 순서
        PROPERTY( RuntimeState )
        vector<CreatureHouse> _listHouse{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listOpenRequest{}; ///< 이 마을이 받은 부탁 중 아직 끝나지 않은 것이다(퀘스트 id)
        PROPERTY( Transient )
        NotificationBuffer<CreatureTownEvent> _eventBuffer;
        PROPERTY( Transient )
        CreatureTownRules          _settings;
        const CreatureLifeCatalog* _pCatalog;
        ReputationState*           _pReputation; ///< 빌린 평판이다(호감도 — 늘 있다)
        QuestLog*                  _pQuestLog;   ///< 빌린 부탁 일지(늘 있다)
        const WorldClock*          _pClock;      ///< 빌린 시계이다(날 — 늘 있다)
        PROPERTY( CustomState )
        GridTopology _topology;
        PROPERTY( Transient )
        LandBinding _land; ///< 빌린 공유 땅(없으면 단독 동작)
        PROPERTY( RuntimeState, Min = 1 )
        uint32 _nextHabitatID{ 1 }; ///< 다음 서식지 번호. 리플렉션 상태 칸이라 `IDAllocator` 대신 값으로 둔다(GridInventory 와 같다)
        PROPERTY( RuntimeState, Min = -1 )
        int32 _lastAttractKey{ constant::invalid_index::kInt32 }; ///< 마지막으로 방문을 굴린 날 x 24 + 시
        PROPERTY( Transient )
        int32 _appealTier;
    };
} // namespace sw
