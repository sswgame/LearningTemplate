/**
 * @file ScheduleCatalog.h
 * @brief NPC 하루 일정의 데이터를 정의합니다.
 * @details 달력 이름, 장소, 활동 슬롯, 끼어들기 종류, 약속, 아키타입, NPC 루틴, 축제와 행사를 담는다.
 *          사람이 고치는 데이터(`*.schedules.xml`)이다.
 *          루틴은 조건, 우선순위, 시간 블록으로 이루어진다. 시간마다 조건이 맞는 블록 중 우선순위가 가장 높은 것이 이긴다.
 *          축제는 우선순위가 높은 행사 블록이라서, 그 시간만 덮고 나머지는 평소 루틴이 그대로 남는다.
 *          스타듀 밸리의 일정과 축제, 스카이림의 Radiant AI 패키지, 동물의 숲 주민의 하루, 페르소나의 요일 일정, RDR2 의 마을 사람이 같은 구조다.
 *          활동은 `ScheduleActivityRegistry` 의 이름으로 고른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCondition.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ScheduleActivityRegistry;
    class XMLNode;

    struct ScheduleLocation;
    struct XMLSourceText;
    template <typename TDef>
    struct PropertyReadResult;

    /** @brief 일정이 가는 장소 하나입니다. */
    REFLECT()
    struct SW_GAME_API SchedulePlaceDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        hashed_string _area{}; ///< `AreaGraph` 의 방 id. 지역 단위 시뮬레이션이 쓴다
        PROPERTY( Required, Units = m )
        float3 _position{};
        PROPERTY( Min = 0.0, Units = m )
        float32 _radius{ 0.0f }; ///< 돌아다니기 범위의 기본값

        ScheduleLocation getLocation() const;
    };
} // namespace sw

namespace sw
{
    /** @brief 활동 슬롯 하나입니다. 벤치나 작업대 같은 위치이며, 스마트 오브젝트가 없을 때 `ScheduleSpotLocator` 가 나눠 줍니다. */
    REFLECT()
    struct SW_GAME_API ScheduleSpotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _kind{};
        PROPERTY()
        hashed_string _area{};
        PROPERTY( Required, Units = m )
        float3 _position{};
        PROPERTY( Min = 1 )
        int32 _capacity{ 1 };

        ScheduleLocation getLocation() const;
    };
} // namespace sw

namespace sw
{
    /** @brief 끼어들기 종류(말 걸기, 전투, 경보)입니다. 우선순위가 높은 것이 위에 쌓입니다. */
    REFLECT()
    struct SW_GAME_API ScheduleInterruptDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        int32 _priority{ 0 };
        PROPERTY( Name = "timeout", Min = 0 )
        int32 _timeoutMinutes{ 0 }; ///< 이만큼 지나면 저절로 끝난다. 0 이면 게임이 끝낼 때까지 간다
    };
} // namespace sw

namespace sw
{
    /** @brief 원소의 `id` 글만 읽는 칸입니다(항목 읽기가 실패해도 오류 문장에 이름을 적는다). */
    REFLECT()
    struct ScheduleElementIDParams
    {
        REFLECT_BODY();
        PROPERTY()
        string _id{};
    };

    /** @brief `<Block>` 의 활동 이름만 읽는 칸입니다(로드 실패 판정이 모든 깊이를 다시 본다). */
    REFLECT()
    struct ScheduleBlockActivityParams
    {
        REFLECT_BODY();
        PROPERTY()
        string _activity{};
    };

    /** @brief 일정 블록 하나입니다. 그 시간에 할 활동을 담습니다. */
    REFLECT()
    struct ScheduleBlockDef
    {
        REFLECT_BODY();

        ScheduleCondition _condition{};
        GameActionCall    _onStart{}; ///< 도착해 활동을 시작할 때 부르는 동작(`onStart="flag.set(open)"`)
        GameActionCall    _onEnd{};   ///< 활동을 끝낼 때 부르는 동작(`onEnd`)
        // 동작 호출 글 · 시각 글은 읽기가 `_onStart` · `_startMinute` 로 옮긴다.
        PROPERTY( Name = "onStart" )
        optional<string> _onStartText{};
        PROPERTY( Name = "onEnd" )
        optional<string> _onEndText{};
        PROPERTY()
        bool _bOvernight{ false };
        PROPERTY()
        hashed_string _activity{};
        PROPERTY()
        hashed_string _place{};
        PROPERTY()
        hashed_string _objectKind{}; ///< `UseObject` 가 쓰는 스마트 오브젝트 종류
        PROPERTY()
        hashed_string _appointment{}; ///< `Meet` 가 쓰는 약속. 시간과 장소는 약속의 것을 쓴다
        PROPERTY()
        hashed_string _animation{}; ///< 비면 활동 종류의 기본 애니메이션
        PROPERTY( Name = "start" )
        optional<string> _startText{}; ///< `HH:MM`
        PROPERTY( Name = "end" )
        optional<string> _endText{};
        int32            _startMinute{ 0 }; ///< 읽을 때 `_startText` 에서 만든다
        int32            _endMinute{ 0 };
        PROPERTY( Name = "every", Min = 1 )
        int32 _wanderMinutes{ 20 }; ///< `Wander` 가 한 위치에 머무는 분
        PROPERTY( Min = 0 )
        optional<float32> _radius{}; ///< `Wander` 의 범위. 비면 장소의 반지름
    };
} // namespace sw

namespace sw
{
    /** @brief 루틴입니다. 조건이 맞는 날 쓰는 일정 블록의 목록입니다. */
    REFLECT()
    struct SW_GAME_API ScheduleRoutineDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string            _id{};
        ScheduleCondition        _condition{};
        vector<ScheduleBlockDef> _listBlock{};
        PROPERTY()
        int32 _priority{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 아키타입입니다. 여러 NPC 가 함께 쓰는 루틴이며, 부모 아키타입의 루틴을 이어받습니다. */
    REFLECT()
    struct SW_GAME_API ScheduleArchetypeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        hashed_string              _parent{};
        vector<ScheduleRoutineDef> _listRoutine{};
    };
} // namespace sw

namespace sw
{
    /** @brief NPC 하나입니다. 읽을 때 자기 루틴과 아키타입 체인의 루틴을 모아 둡니다. 같은 id 면 자기 것이 덮어씁니다. */
    REFLECT()
    struct SW_GAME_API NPCScheduleDef
    {
        REFLECT_BODY();

        static constexpr float32 kMinUnitsPerMinute = 0.01f; ///< `speed` 의 하한(0 이면 이동이 끝나지 않는다)

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        hashed_string _archetype{};
        PROPERTY()
        hashed_string _home{};
        PROPERTY( Name = "idle" )
        hashed_string _idleActivity{}; ///< 어느 블록도 없는 시간의 활동(기본 `StayHome`)
        PROPERTY( Name = "tags" )
        vector<TagID>              _listTag{};     ///< 처음 태그(직업, 성격)
        vector<ScheduleRoutineDef> _listRoutine{}; ///< 자기 루틴 다음에 아키타입 체인의 루틴이 온다
        PROPERTY( Name = "speed", Min = 0.01 )
        float32 _unitsPerMinute{ 60.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 축제나 행사입니다. 조건이 맞는 날 참가자의 그 시간을 덮는 블록입니다. */
    REFLECT()
    struct SW_GAME_API ScheduleEventDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string     _id{};
        ScheduleCondition _condition{};
        PROPERTY( Name = "npcs" )
        vector<hashed_string> _listNPC{}; ///< 참가 NPC id
        PROPERTY( Name = "archetypes" )
        vector<hashed_string>    _listArchetype{}; ///< 참가 아키타입(체인 어디에 있어도 된다). NPC 와 아키타입이 둘 다 비면 모두 참가한다
        vector<ScheduleBlockDef> _listBlock{};
        PROPERTY()
        int32 _priority{ 100 };
    };
} // namespace sw

namespace sw
{
    /** @brief 약속입니다. 두 NPC 이상의 일정이 함께 가리키는 만남(시간과 장소)이며, 참가자는 `Meet` 블록이 이 약속을 가리키는 NPC 입니다. */
    REFLECT()
    struct SW_GAME_API ScheduleAppointmentDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string         _place{};
        ScheduleCondition     _condition{};
        vector<hashed_string> _listAttendee{}; ///< 읽을 때 채운다(읽은 순서)
        PROPERTY( Name = "start" )
        optional<string> _startText{}; ///< `HH:MM`
        PROPERTY( Name = "end" )
        optional<string> _endText{};
        int32            _startMinute{ 0 }; ///< 읽을 때 `_startText` 에서 만든다
        int32            _endMinute{ 0 };
        PROPERTY( Name = "wait", Min = 0 )
        int32 _waitMinutes{ 30 }; ///< 시작 뒤 이만큼 기다려도 모두 오지 않으면 그날 약속은 깨진다
        PROPERTY()
        int32 _priority{ 50 };
    };
} // namespace sw

namespace sw
{
    /**
     * @class ScheduleCatalog
     * @brief `<Schedules>` XML 을 읽습니다.
     * @code
     *     <Schedules>
     *       <Calendar days="Mon,Tue,Wed,Thu,Fri,Sat,Sun" seasons="Spring,Summer,Fall,Winter" weathers="sunny,rain"/>
     *       <Place id="store" area="town" position="20 0 4" radius="2"/>
     *       <Spot id="bench_a" kind="Bench" area="park" position="30 0 10" capacity="1"/>
     *       <Interrupt id="Talk" priority="10" timeout="30"/>
     *       <Appointment id="lunch" place="saloon" start="12:00" end="13:00" wait="30" priority="50" days="Fri"/>
     *       <Archetype id="villager"><Routine id="base"><Block start="0:00" end="7:00" activity="Sleep"/></Routine></Archetype>
     *       <NPC id="pierre" archetype="villager" home="pierre_home" speed="60" tags="Job.Shopkeeper">
     *         <Routine id="weekday" priority="0" days="Mon,Tue,Wed,Thu,Fri">
     *           <Block start="9:00" end="17:00" activity="WorkAt" place="store" animation="Sweep" onStart="flag.set(storeOpen)" onEnd="flag.set(storeOpen, 0)"/>
     *           <Block activity="Meet" appointment="lunch"/>
     *         </Routine>
     *         <Routine id="rainy" priority="10" weathers="rain"><Block start="17:00" end="22:00" activity="StayHome"/></Routine>
     *       </NPC>
     *       <Event id="egg_festival" priority="100" seasons="Spring" daysOfSeason="13" archetypes="villager">
     *         <Block start="9:00" end="14:00" activity="Attend" place="square"/>
     *       </Event>
     *     </Schedules>
     * @endcode
     * @details 시각은 `H:MM`(0:00..24:00)으로 적는다. 자정을 넘는 블록은 `overnight="true"` 를 적고(`22:00` 부터 `6:00` 까지) 두 블록으로 나눠 읽는다.
     *          엄격도(카탈로그 공통 계약 — docs/agents/AssetLoading.md "데이터 파일 읽기"):
     *          - 같은 파일의 id 연결(장소 · 약속 · 아키타입 · NPC — 약속 장소, NPC 집 · 아키타입, 아키타입 부모, 행사 참가자, 블록의 장소 · 약속)은 참조 표
     *            (`engine/settings/datacatalogreferences.xml` 의 `Schedules`)가 보고, 깨지면 로드 · 쿠킹 실패다.
     *          - 코드 등록 이름(활동 — 블록 `activity` · NPC `idle`)은 표로 적을 수 없어 이 카탈로그가 본다(`validateActivityNames`). 모르면 오류이고 로드 실패다.
     *          - 원소 자기 칸의 오류(모르는 속성 · 원소, 요일 · 계절 · 날씨, 시각, 시작 ≥ 끝, 겹치는 블록)는 경고하고 그 항목을 뺀다. 아키타입 순환은 부모를 끊는다.
     */
    class SW_GAME_API ScheduleCatalog : public XMLCatalog<ScheduleCatalog>
    {
        friend class XMLCatalog<ScheduleCatalog>;

    public:
        /** @brief 이 데이터 종류입니다(등록은 `ScheduleCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 접미사가 없어 타입 있는 참조 `AssetRef<ScheduleCatalog>` 는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType = AssetTypeDef::makeDataFile( "schedules", AssetPathRule{ {}, {}, ".schedules.xml" }, {} );
        ScheduleCatalog();

        void clear();

        /** @brief "9:30", "24:00", "9" 같은 글을 분으로 읽습니다. 범위(0..1440) 밖이거나 틀린 글이면 false 입니다. */
        [[nodiscard]] static bool parseClockMinutes( string_view text, int32& outMinutes );

        const ScheduleActivityRegistry& getActivityRegistry() const;
        /** @brief 활동 이름을 검사할 레지스트리를 정합니다. 주지 않으면 기본 종류만 가진 레지스트리를 쓰며, 읽기 전에 정해야 합니다. */
        void                                  setActivityRegistry( const ScheduleActivityRegistry* pRegistry ) { _pActivityRegistry = pRegistry; }
        const ScheduleConditionSchema&        getConditionSchema() const { return _conditionSchema; }
        const SchedulePlaceDef*               findPlace( const hashed_string& id ) const { return _placeCatalog.find( id ); }
        const NPCScheduleDef*                 findNPC( const hashed_string& id ) const { return _npcCatalog.find( id ); }
        const ScheduleArchetypeDef*           findArchetype( const hashed_string& id ) const { return _archetypeCatalog.find( id ); }
        const ScheduleAppointmentDef*         findAppointment( const hashed_string& id ) const { return _appointmentCatalog.find( id ); }
        [[nodiscard]] optional<int32>         findAppointmentIndex( const hashed_string& id ) const { return _appointmentCatalog.findIndex( id ); }
        const ScheduleInterruptDef*           findInterrupt( const hashed_string& id ) const { return _interruptCatalog.find( id ); }
        const vector<ScheduleSpotDef>&        getSpots() const { return _spotCatalog.getAll(); }
        const vector<NPCScheduleDef>&         getNPCs() const { return _npcCatalog.getAll(); }
        const vector<ScheduleEventDef>&       getEvents() const { return _eventCatalog.getAll(); }
        const vector<ScheduleAppointmentDef>& getAppointments() const { return _appointmentCatalog.getAll(); }
        /** @brief NPC @p npc 가 행사 @p event 의 참가자면 true 입니다(NPC · 아키타입이 둘 다 비면 모두 참가). 계획의 후보 모으기와 개발 설명 글이 같은 판정을 읽는다. */
        [[nodiscard]] bool isEventAttendee( const NPCScheduleDef& npc, const ScheduleEventDef& event ) const;

    private:
        /** @brief 아키타입 체인(자기부터 부모 쪽으로)에 @p archetypeID 가 있으면 true 입니다. */
        bool isNPCOfArchetype( const NPCScheduleDef& npc, const hashed_string& archetypeID ) const;

        static constexpr const utf8* kXMLRootName = "Schedules"; ///< 루트 원소(`XMLCatalog`)

        XMLElementReadResult loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief 원소 종류별 읽기입니다. 더했으면 true 입니다. 잘못된 원소는 오류를 남기고 더하지 않습니다(그 오류로 카탈로그 전체가 실패한다). */
        [[nodiscard]] bool loadCalendar( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool loadPlace( const XMLNode& node, ValidationContext& context, const utf8* pID );
        [[nodiscard]] bool loadSpot( const XMLNode& node, ValidationContext& context, const utf8* pID );
        [[nodiscard]] bool loadInterrupt( const XMLNode& node, ValidationContext& context, const utf8* pID );
        [[nodiscard]] bool loadAppointment( const XMLNode& node, ValidationContext& context, const utf8* pID );
        [[nodiscard]] bool loadArchetype( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, const utf8* pID );
        [[nodiscard]] bool loadNPC( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, const utf8* pID );
        [[nodiscard]] bool loadEvent( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, const utf8* pID );
        /** @brief `Routine` 자식을 모두 읽어 @p outListRoutine 에 더합니다. 틀린 루틴이나 모르는 자식(`XMLElementReadResult::readChildren`)이 있으면 false 입니다. */
        [[nodiscard]] bool readRoutineChildren( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, string_view ownerID, vector<ScheduleRoutineDef>& outListRoutine ) const;
        /** @brief `Block` 자식을 모두 `readBlock` 으로 읽습니다(행사 · 루틴). 모르는 자식이 있으면 false 입니다. */
        [[nodiscard]] bool readBlockChildren( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, string_view ownerName, bool bInRoutine, vector<ScheduleBlockDef>& inoutListBlock ) const;
        /** @brief 루틴 하나를 새 값으로 읽어 돌려줍니다. id 가 없거나 우선순위 · 조건이 깨졌으면 오류를 남기고 `_bValid` 가 false 입니다(부르는 쪽이 넣지 않는다). */
        [[nodiscard]] PropertyReadResult<ScheduleRoutineDef> readRoutine( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, string_view ownerName ) const;
        /**
         * @brief 블록을 읽어 @p inoutListBlock 에 더합니다. 쓸 수 없는 블록이면 경고하고 더하지 않습니다. @p bInRoutine 이면 `Meet` 를 받습니다.
         * @details 자정을 넘는 블록(`overnight="true" start="22:00" end="6:00"`)은 `[22:00, 24:00)` 과 `[0:00, 6:00)` 두 블록으로 나눠 더합니다.
         *          조건은 두 블록이 같고, 각 블록이 그날에 대해 따로 판정합니다.
         *          `overnight` 표시가 없는 start ≥ end 는 실수라서 경고하고 뺍니다.
         */
        void readBlock( const XMLNode& node, ValidationContext& context, string_view ownerName, bool bInRoutine, vector<ScheduleBlockDef>& inoutListBlock ) const;
        /** @brief 블록 하나를 읽습니다. 자정을 넘는 블록이면 @p outTailEndMinute 에 다음 날 새벽 블록의 끝(분)을 적고 `outBlock` 은 24:00 에서 끝납니다. 아니면 -1 입니다. */
        [[nodiscard]] bool readSingleBlock( const XMLNode& node, ValidationContext& context, string_view ownerName, bool bInRoutine, ScheduleBlockDef& outBlock,
                                            int32& outTailEndMinute ) const;
        void               warnOverlappingBlocks( const vector<ScheduleBlockDef>& listBlock, ValidationContext& context, string_view ownerName ) const;
        /**
         * @brief 원문의 모든 `Block` 의 `activity` 가 활동 레지스트리에 있는지 봅니다(NPC 의 `idle` 은 `loadNPC` 가 보고 `_bUnknownIdleActivity` 에 적는다).
         * @return 모르는 이름이 있으면 오류를 남기고 false 입니다(로드 실패 — 코드 등록 이름은 참조 표에 적을 수 없다).
         */
        [[nodiscard]] bool validateActivityNames( const XMLNode& root, ValidationContext& context ) const;
        /** @brief NPC 마다 아키타입 체인의 루틴을 이어 붙이고 약속 참가자를 모읍니다. 순환이나 모르는 이름은 경고합니다. */
        void resolveReferences( ValidationContext& context );

    private:
        GameCatalog<SchedulePlaceDef>       _placeCatalog;
        GameCatalog<ScheduleSpotDef>        _spotCatalog;
        GameCatalog<ScheduleInterruptDef>   _interruptCatalog;
        GameCatalog<ScheduleAppointmentDef> _appointmentCatalog;
        GameCatalog<ScheduleArchetypeDef>   _archetypeCatalog;
        GameCatalog<NPCScheduleDef>         _npcCatalog;
        GameCatalog<ScheduleEventDef>       _eventCatalog;
        ScheduleConditionSchema             _conditionSchema;
        const ScheduleActivityRegistry*     _pActivityRegistry;
        uint8                               _bUnknownIdleActivity : 1; ///< 이번 읽기에서 집 활동이 아닌 `idle` 을 만났다 — 로드 실패다(`loadRoot` 가 지우고 본다)
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<ScheduleCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, ScheduleCatalog );
} // namespace sw
