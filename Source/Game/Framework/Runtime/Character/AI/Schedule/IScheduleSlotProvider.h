/**
 * @file IScheduleSlotProvider.h
 * @brief 활동 슬롯 제공자입니다. `UseObject` 블록이 "벤치 하나", "작업대 하나" 를 시간 창으로 예약하는 인터페이스와, 데이터의 `<Spot>` 으로 나눠 주는 기본 구현을 둡니다.
 * @details 스마트 오브젝트는 점유할 수 있는 슬롯입니다. 플레이어와 AI 가 같이 쓰는 벤치, 작업대, 엄폐물이 그 예입니다.
 *          스마트 오브젝트 시스템이 이 인터페이스를 구현해 `ScheduleSimulation::setActivityLocator` 로 등록합니다.
 *          예약은 멱등이어야 합니다. 같은 NPC, 종류, 날, 겹치는 시간 창이면 같은 예약을 돌려줍니다(요청 창이 더 넓으면 예약 창을 넓히고, 넓힐 자리가 없으면 새로 고릅니다).
 *          그래서 계획을 다시 세워도 슬롯이 바뀌지 않고, 저장에서 복원한 예약을 그대로 다시 고릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ScheduleLocation;
    struct ScheduleReservationSaveState;

    class ScheduleCatalog;

    /** @brief 예약 요청입니다. 시간은 그날의 분입니다. */
    struct ScheduleReserveRequest
    {
        hashed_string _npc{};
        hashed_string _objectType{};
        hashed_string _area{}; ///< 이 지역의 슬롯을 먼저 고른다. 비면 아무 지역
        float3        _near{}; ///< 같은 조건이면 여기서 가까운 슬롯을 고른다
        int32         _day{ 0 };
        int32         _startMinute{ 0 };
        int32         _endMinute{ 0 };
    };

    /**
     * @class IScheduleSlotProvider
     * @brief 활동 슬롯을 예약하고 반납합니다. 같은 요청 순서에 늘 같은 답이어야 합니다. 화면 밖 시뮬레이션, 저장, 재생이 이 결정성에 기댑니다.
     */
    class IScheduleSlotProvider
    {
    public:
        IScheduleSlotProvider()                                              = default;
        virtual ~IScheduleSlotProvider()                                     = default;
        IScheduleSlotProvider( const IScheduleSlotProvider& )                = default;
        IScheduleSlotProvider& operator=( const IScheduleSlotProvider& )     = default;
        IScheduleSlotProvider( IScheduleSlotProvider&& ) noexcept            = default;
        IScheduleSlotProvider& operator=( IScheduleSlotProvider&& ) noexcept = default;

        /** @brief 슬롯을 예약합니다. 빈 슬롯이 없으면 false 이고, 일정은 블록의 `place` 나 집으로 물러섭니다. 예약 id 는 0 이 아닙니다. */
        [[nodiscard]] virtual bool reserve( const ScheduleReserveRequest& request, ScheduleLocation& outLocation, uint32& outReservationID ) = 0;
        virtual void               release( uint32 reservationID )                                                                           = 0;
        /** @brief 예약을 저장 상태로 채웁니다(`ScheduleSimulation::fillSaveState` 가 부른다). */
        virtual void fillState( vector<ScheduleReservationSaveState>& outListReservation ) const = 0;
        /** @brief 지금 예약을 버리고 저장 상태의 예약으로 바꿉니다. 사라진 슬롯의 예약은 버립니다(다시 세운 계획이 새 슬롯을 고른다). */
        virtual void restoreState( const vector<ScheduleReservationSaveState>& listReservation ) = 0;
    };

    /**
     * @brief 예약하는 슬롯 하나입니다. 스마트 오브젝트는 (오브젝트, 슬롯 번호), 카탈로그 자리는 (0, 자리 번호)입니다.
     * @details 언리얼 `FSmartObjectSlotHandle`(오브젝트 핸들 + 슬롯 번호)과 같은 꼴이다. 제공자마다 따로 두던 슬롯 칸을 하나로 모았다.
     *          씬 오브젝트는 씬 안의 영속 정체인 파일 id(`_fileID`)로 가린다. 오브젝트가 내려가도(스트리밍 셀 · 데이터 레이어) 열쇠가 그대로라, 새 런타임 id 로 다시 오른 오브젝트가
     *          같은 예약을 받는다(언리얼 스마트 오브젝트가 액터가 내려가도 컬렉션의 영속 핸들로 런타임 항목을 드는 자리). 파일 id 가 없는 오브젝트만 런타임 id(`_objectID`)로 가린다.
     */
    struct ScheduleSlotKey
    {
        uint64 _objectID{ 0 }; ///< 런타임 오브젝트 id. 파일 id 로 가리는 슬롯과 카탈로그 자리는 0 이다
        int32  _index{ 0 };
        uint64 _fileID{ 0 }; ///< 씬 오브젝트의 파일 id(`Scene::getOrAssignFileID`). 0 이면 없다

        bool operator==( const ScheduleSlotKey& other ) const noexcept { return _objectID == other._objectID && _index == other._index && _fileID == other._fileID; }
        bool operator!=( const ScheduleSlotKey& other ) const noexcept { return ( *this == other ) == false; }
    };

    /**
     * @class ScheduleReservationList
     * @brief 활동 슬롯 제공자가 공유하는 시간 창 예약 표입니다. 예약 id 를 나눠 주고, 겹침 · 정원 판정, 멱등 예약의 창 넓히기, 저장 복원의 id 검사를 한 곳에서 합니다.
     * @details 슬롯을 고르고 자리를 구하는 일은 제공자(`ScheduleSpotSlotProvider` · `SmartObjectScheduleSlotProvider`)가 하고, 이 표는 슬롯 열쇠만 안다.
     */
    class SW_GAME_API ScheduleReservationList
    {
    public:
        /** @brief NPC 하나가 그날 한 시간 창 동안 슬롯 하나를 쥔 예약입니다. 시간은 그날의 분이고 창은 [시작, 끝) 입니다. */
        struct Reservation
        {
            hashed_string   _npc{};
            hashed_string   _type{};
            uint32          _id{ 0 };
            ScheduleSlotKey _slot{};
            float3          _position{}; ///< 예약할 때의 슬롯 자리(절대). 오브젝트가 내려가 있는 동안 제공자가 이 자리로 답한다
            int32           _day{ 0 };
            int32           _startMinute{ 0 };
            int32           _endMinute{ 0 };

            /** @brief 창이 [@p startMinute, @p endMinute) 와 겹치면 true 입니다. */
            bool overlaps( int32 startMinute, int32 endMinute ) const noexcept { return _startMinute < endMinute && startMinute < _endMinute; }
            /** @brief 요청한 NPC · 종류 · 날의 겹치는 창이면(멱등 예약이 돌려줄 그 예약이면) true 입니다. */
            bool isHeldFor( const ScheduleReserveRequest& request ) const noexcept
            {
                return _npc == request._npc && _type == request._objectType && _day == request._day && overlaps( request._startMinute, request._endMinute );
            }
        };

        ScheduleReservationList();

        /** @brief 예약을 모두 지우고 id 를 1 부터 다시 나눕니다. */
        void clear();

        const vector<Reservation>& getAll() const { return _listReservation; }
        size_t                     getCount() const { return _listReservation.size(); }
        const Reservation*         findByID( uint32 reservationID ) const;

        /** @brief 그 슬롯 · 날에 [@p startMinute, @p endMinute) 와 겹치는 창을 든, @p npc 아닌 NPC 의 예약 수입니다. */
        int32 countOthersOverlapping( const hashed_string& npc, const ScheduleSlotKey& slot, int32 day, int32 startMinute, int32 endMinute ) const;

        /**
         * @brief @p index 의 예약 창을 요청 창까지 넓힙니다. 넓힌 창에서 그 슬롯을 든 다른 NPC 가 @p capacity 이상이면 바꾸지 않고 false 입니다(나머지 시간은 남의 것이다).
         * @details 옛 창만 들면 나머지 시간을 남이 겹쳐 잡는다. 넓히지 않아도 정원을 다시 본다 — 데이터에서 정원이 줄었거나 다른 쪽이 차지한 저장을 복원했으면 새 슬롯을 고르게 한다.
         */
        [[nodiscard]] bool tryExtend( size_t index, const ScheduleReserveRequest& request, int32 capacity );
        /** @brief 요청의 NPC · 종류 · 날 · 창으로 자리 @p position(절대)의 @p slot 을 예약하고 새 id 를 돌려줍니다. */
        uint32 add( const ScheduleReserveRequest& request, const ScheduleSlotKey& slot, const float3& position );
        void   removeAt( size_t index );
        void   release( uint32 reservationID );

        /**
         * @brief 저장한 예약 하나를 자리 @p position(절대)의 슬롯 @p slot 으로 되살립니다. 깨진 저장의 id(0 · 최댓값 · 이미 있는 id)면 버리고 false 입니다.
         * @details 0 은 "예약 없음" 이고 겹친 id 는 `release` 가 하나만 지워 남은 쪽이 그날 슬롯을 끝까지 쥔다. 최댓값은 다음 id 가 0 으로 돈다.
         */
        bool restore( const ScheduleReservationSaveState& state, const ScheduleSlotKey& slot, const float3& position );

    private:
        vector<Reservation> _listReservation;
        IDAllocator<uint32> _reservationIDAllocator;
    };

    /**
     * @class ScheduleSpotSlotProvider
     * @brief 카탈로그의 `<Spot>` 을 나눠 주는 기본 제공자입니다.
     * @details 같은 지역, 가까운 슬롯, 카탈로그 순서로 고릅니다. 겹치는 시간 창의 예약이 `capacity` 만큼 차면 그 슬롯은 찬 것입니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API ScheduleSpotSlotProvider : public IScheduleSlotProvider
    {
    public:
        REFLECT_BODY( DevReflect );
        ScheduleSpotSlotProvider();

        void initialize( const ScheduleCatalog& catalog );
        void clear();

        [[nodiscard]] bool reserve( const ScheduleReserveRequest& request, ScheduleLocation& outLocation, uint32& outReservationID ) override;
        void               release( uint32 reservationID ) override;

        void fillState( vector<ScheduleReservationSaveState>& outListReservation ) const override;
        void restoreState( const vector<ScheduleReservationSaveState>& listReservation ) override;

    private:
        const ScheduleCatalog* _pCatalog;
        PROPERTY( NoSave )
        ScheduleReservationList _reservationList; ///< 슬롯 열쇠는 (0, 카탈로그 자리 번호)
    };
} // namespace sw
