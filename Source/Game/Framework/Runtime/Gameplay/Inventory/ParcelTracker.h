/**
 * @file ParcelTracker.h
 * @brief 게임 안 택배(소포)와 배달 의뢰입니다. 싱글 · 로컬용이고 시간은 게임 날짜(`advanceDay`)입니다.
 * @details 검은사막의 창고 운송(거리에 비례한 요금, 이어지지 않은 거점은 할증, 도착지에서 받고 자리가 없으면 못 받음)과 레드 데드 온라인의 밀주 배달(화물이 상하면 보수가 준다)을 빌렸다.
 *          플레이어끼리의 온라인 소포는 우편 서버가 정본이라 여기서 다루지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class StorageVault;
    class Wallet;

    /** @brief 택배 · 의뢰 조작의 결과입니다. */
    ENUM()
    enum class DeliveryResult : uint8
    {
        Ok = 0,
        NotOwned,       ///< 가방 칸에 그만큼 없다
        NotEnoughMoney, ///< 요금이 모자라다
        UnknownParcel,  ///< 그 번호의 소포가 없다
        NotHere,        ///< 도착지가 다르다
        InTransit,      ///< 아직 가는 중이다
        NoRoom,         ///< 도착지 창고에 자리가 없다(소포는 남는다)
        NoContract,     ///< 맡은 의뢰가 없다
        Busy,           ///< 이미 의뢰를 맡았다
        Expired,        ///< 기한이 지났다
        Destroyed,      ///< 화물이 다 상했다
        Bound,          ///< 귀속 아이템은 부치지 못한다
        Count,
    };

    /**
     * @class ParcelTracker
     * @brief 부친 소포의 목록입니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API ParcelTracker
    {
    public:
        /** @brief 택배 요금 · 시간 규칙입니다. */
        struct DeliveryRules
        {
            hashed_string _currency{};
            int64         _baseFee{ 0 };
            int64         _feePerDistance{ 0 };
            int32         _distancePerDay{ 1 };     ///< 하루에 가는 거리(1 이상)
            int32         _unlinkedMultiplier{ 3 }; ///< 거점이 이어지지 않은 곳의 요금 배율(1 이상)
            int32         _holdDays{ 7 };           ///< 도착한 소포를 안 받고 두는 날. 지나면 보낸 곳으로 반송한다
        };

        /** @brief 소포 하나입니다. */
        struct DeliveryParcel
        {
            vector<InventorySlot> _listPiece{};
            hashed_string         _origin{};
            hashed_string         _destination{};
            int64                 _feeDue{ 0 }; ///< 착불이면 받는 쪽이 낼 요금, 아니면 0
            int32                 _id{ 0 };
            int32                 _travelDays{ 0 }; ///< 편도 날 수
            int32                 _daysLeft{ 0 };   ///< 0 이면 도착해 받기를 기다린다
            int32                 _daysWaiting{ 0 };
            uint8                 _bReturned{ SW_FALSE }; ///< 반송 중 · 반송 도착이다. 반송된 소포는 다시 반송하지 않는다(잃지 않는다)
        };

        REFLECT_BODY( DevReflect );
        static constexpr StateFormatDesc kStateFormat{ "DLVB" };

        explicit ParcelTracker( const DeliveryRules& rates );

        /**
         * @brief 가방 칸에서 @p count 개를 부칩니다. @p bCollectOnDelivery 면 착불이라 지금 요금을 내지 않습니다. 실패하면 아무것도 바뀌지 않습니다.
         * @p outParcelID 는 성공했을 때만 씁니다.
         */
        DeliveryResult send( Inventory& bag, int32 bagSlot, int32 count, const hashed_string& origin, const hashed_string& destination, int32 distance, bool bLinked,
                             bool bCollectOnDelivery, Wallet& wallet, int32* pOutParcelID = nullptr );
        /** @brief 도착지 @p place 의 창고 @p vault 로 받습니다. 착불 요금은 이때 냅니다. 실패하면 소포는 남습니다. */
        DeliveryResult claim( int32 parcelID, const hashed_string& place, StorageVault& vault, Wallet& wallet );
        /** @brief 하루를 넘깁니다. 도착 뒤 `_holdDays` 동안 안 받은 소포는 반송합니다(반송은 착불이 없습니다). */
        void advanceDay();

        const vector<DeliveryParcel>& getParcels() const { return _listParcel; }

        SW_DECLARE_STATE_IO();

    private:
        /** @brief 요금입니다. 음수 거리면 값이 없습니다. int64 끝에서 멈춥니다. */
        FUNCTION( TestCallable )
        optional<int64> computeFee( int32 distance, bool bLinked ) const;

    private:
        vector<DeliveryParcel> _listParcel;
        DeliveryRules          _rates;
        int32                  _nextID;
    };

    /** @brief 화물을 지고 가는 빠르기입니다. 달리면 화물이 상합니다. */
    ENUM()
    enum class DeliveryMovement : uint8
    {
        Stop = 0,
        Walk,
        Run,
        Count,
    };

    /** @brief 화물을 싣고 가는 쪽(동료 · 수레)입니다. 이름이 비면 아직 싣지 않은 것입니다. */
    struct DeliveryCarrierDef
    {
        hashed_string _name{};
        float32       _walkSpeed{ 0.0f }; ///< 걷는 속도(m/s)
        float32       _runSpeed{ 0.0f };  ///< 달리는 속도(m/s)
        float32       _runImpact{ 0.0f }; ///< 달릴 때 1 m 마다 화물이 받는 충격
    };

    /**
     * @class DeliveryContract
     * @brief 맡은 배달 의뢰 하나의 진행입니다. 화물 상태는 1 에서 시작해 충격으로 깎이고, 보수는 상태에 비례합니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API DeliveryContract
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 배달 의뢰 하나의 조건입니다. */
        REFLECT( DevReflect )
        struct JobDef
        {
            REFLECT_BODY( DevReflect );
            hashed_string _destination{};
            hashed_string _currency{};
            int64         _reward{ 0 };
            int32         _daysLimit{ 1 };
            float32       _fragility{ 1.0f }; ///< 충격 1 이 화물 상태를 깎는 비율
            float32       _distance{ 0.0f };  ///< 도착지까지 거리(m). 0 이면 맡는 즉시 도착해 있다
        };

        static constexpr StateFormatDesc kStateFormat{ "DLVJ" };

        DeliveryContract();

        DeliveryResult accept( const JobDef& job );
        /** @brief 화물이 받은 충격입니다(부딪힘 · 떨어짐). 음수 · 유한하지 않은 값은 버립니다. */
        void damage( float32 impact );
        /** @brief 화물을 @p carrier 에 싣습니다. 의뢰가 없으면 `NoContract`, 이미 실었으면 `Busy`, 이름 없는 운반자는 `NotOwned` 입니다. */
        DeliveryResult load( const DeliveryCarrierDef& carrier );
        /** @brief 실은 쪽의 빠르기를 정합니다. 싣기 전에는 아무것도 하지 않습니다. */
        void setMovement( DeliveryMovement movement );
        /** @brief @p elapsed 만큼 나아갑니다. 달리면 간 거리만큼 화물이 상하고, 다 상한 화물은 멈춥니다. */
        void advance( GameSeconds elapsed );
        /** @brief 하루를 넘깁니다. 기한이 지나면 다음 `complete` 가 `Expired` 입니다. */
        void advanceDay();
        /** @brief @p place 에 넘깁니다. 성공 · 기한 지남 · 다 상함은 의뢰를 끝내고, `NotHere` · 가는 중(`InTransit`)은 남깁니다. @p outPaid 는 성공했을 때 낸 보수입니다. */
        DeliveryResult complete( const hashed_string& place, Wallet& wallet, int64& outPaid );

        bool             isActive() const { return _bActive == SW_TRUE; }
        float32          getCondition() const { return _condition; }
        int32            getDaysLeft() const { return _daysLeft; }
        const JobDef&    getJob() const { return _job; }
        DeliveryMovement getMovement() const { return _movement; }
        bool             isLoaded() const { return isActive() && _carrier._name.empty() == false; }
        /** @brief 실은 쪽입니다. 싣지 않았으면 이름이 빕니다. */
        const DeliveryCarrierDef& getCarrier() const { return _carrier; }
        /** @brief 간 거리의 비율(0 ~ 1)입니다. 의뢰가 없으면 0 입니다. */
        float32 getProgress() const;

        SW_DECLARE_STATE_IO();

    private:
        JobDef             _job;
        DeliveryCarrierDef _carrier;
        float32            _condition;
        float32            _travelled;
        int32              _daysLeft;
        DeliveryMovement   _movement;
        uint8              _bActive;
    };
} // namespace sw
