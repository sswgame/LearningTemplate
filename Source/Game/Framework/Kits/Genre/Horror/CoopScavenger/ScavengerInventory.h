/**
 * @file ScavengerInventory.h
 * @brief 들고 다니는 슬롯을 구현합니다. 슬롯 수(기본 4), 양손 아이템(드는 동안 다른 것을 줍지 못한다), 무게에 따른 이동 속도 감소를 다룹니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerCatalog.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerFacility.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ValidationContext;

    /** @brief 줍기 결과입니다. */
    ENUM()
    enum class ScavengerPickupResult : uint8
    {
        Ok = 0,
        SlotsFull,
        HandsFull,   ///< 양손 아이템을 들고 있다
        NotFound,    ///< 그 방에 없다
        Unavailable, ///< 죽었거나 내리지 않았다
    };

    /**
     * @class ScavengerInventory
     * @brief 한 사람이 든 것을 관리합니다. 이동 속도 배율은 max(최소, 1 - 무게 x 무게당 감소)입니다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_KIT_API ScavengerInventory
    {
    public:
        REFLECT_BODY();

        ScavengerInventory();

        void initialize( const ScavengerInventoryDef& settings );
        /** @brief 넣을 수 있는지 확인합니다(슬롯 수와 양손 여부). */
        ScavengerPickupResult evaluatePickup() const;
        /** @brief 넣습니다. `evaluatePickup` 이 Ok 가 아니면 넣지 않고 그 결과를 반환합니다. */
        ScavengerPickupResult add( const ScavengerScrap& scrap );
        /** @brief 고유 번호로 꺼냅니다. 없으면 false 를 반환합니다. */
        [[nodiscard]] bool tryRemove( uint32 uid, ScavengerScrap& outScrap );
        /** @brief 모두 꺼내 @p outListScrap 뒤에 붙입니다(내려놓을 때와 죽었을 때 씁니다). */
        void takeAll( vector<ScavengerScrap>& outListScrap );

        float32                       computeSpeedScale() const;
        int32                         computeValue() const;
        int32                         getCount() const { return static_cast<int32>( _listScrap.size() ); }
        const vector<ScavengerScrap>& getScraps() const { return _listScrap; }

        /**
         * @brief 든 것을 씁니다. 설정(슬롯 수와 무게)은 `initialize` 에서 받으므로 저장하지 않습니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 데이터가 깨졌거나 슬롯 수를 넘으면 false 를 반환하고 상태는 그대로입니다(`validateRead`).
         */
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }
        /** @brief 칸 사이 검사입니다. 든 수가 `initialize` 가 넣은 슬롯 수를 넘으면 거절합니다. */
        void validateRead( ValidationContext& context ) const;

    private:
        FUNCTION( TestCallable )
        float32 computeWeight() const;
        FUNCTION( TestCallable )
        bool isHoldingTwoHanded() const;

    private:
        PROPERTY( RuntimeState )
        vector<ScavengerScrap> _listScrap{};
        PROPERTY( NoSave )
        ScavengerInventoryDef _settings; ///< `initialize` 가 넣는 설정이라 싣지 않는다
    };
} // namespace sw
