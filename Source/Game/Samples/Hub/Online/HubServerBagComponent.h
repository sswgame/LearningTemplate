/**
 * @file HubServerBagComponent.h
 * @brief 같은 오브젝트의 가방(`CharacterEquipmentComponent` 의 가방 · 장비, 없으면 `InventoryComponent`)에 서버 원장의 장비 개체를 비춥니다. 원장이 원본이라 지갑 응답 · 알림을 받을 때마다 다시 맞춥니다.
 *        가방에서 닳은 서버 장비의 마모는 서버에 보고합니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Inventory;

    /**
     * @class HubServerBagComponent
     * @brief 플레이어의 가방에 서버 장비 개체가 나타나게 합니다. 로그인하지 않았거나 지갑을 아직 받지 못했으면 아무것도 바꾸지 않습니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Hub Server Bag", Tooltip = "Mirrors the server ledger's equipment into the bag on this object (Character Equipment, or else Inventory)", TickMode = Main )
    class HubServerBagComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( HubServerBagComponent );

        explicit HubServerBagComponent( GameObject& owner );
        ~HubServerBagComponent() override;

        /** @brief 원장 사본이나 가방이 바뀌었으면 틱 뒤에 다시 비춥니다. */
        void onTick( TickContext& context ) override;
        /** @brief 쌓인 마모를 간격을 기다리지 않고 보냅니다. */
        void onEndPlay() override;

        /** @brief 비추는 가방입니다. 가방 컴포넌트가 없거나 아직 열리지 않았으면 nullptr 입니다. */
        const Inventory* findBag() const;
        /** @brief 가방에 든 정의 @p itemID 의 서버 장비 개체 수입니다. */
        FUNCTION( Watch = "Hub.OnlineBag", Tooltip = "Server equipment of the item key held in the bag" )
        int32 countServerItems( const hashed_string& itemID ) const;

    private:
        void mirror();
        /** @brief 마모를 처음 것은 바로, 그 뒤로는 간격마다 모아 보냅니다. */
        void reportWear();

    private:
        PROPERTY( Category = "Online", DisplayName = "Wear Report Interval", Tooltip = "Shortest time between two durability reports to the server; the server keeps a record of each report", Min = 0.1, Units = s )
        Duration _wearReportInterval{ Duration::fromSeconds( 10 ) };
        PROPERTY( Transient )
        Countdown _wearReport; ///< 다음 보고까지 남은 시간
        PROPERTY( Transient )
        uint32 _mirroredRevision; ///< 비춘 때의 `EconomyClient::getRevision`
        PROPERTY( Transient )
        uint32 _mirroredBagRevision; ///< 비춘 뒤의 가방 판. 세이브를 읽어 가방이 바뀌면 다시 비춘다
    };
} // namespace sw
