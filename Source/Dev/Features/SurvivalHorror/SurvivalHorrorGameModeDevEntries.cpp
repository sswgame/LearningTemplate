#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/Component/SurvivalHorrorGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSurvivalHorrorField{};
        template <>
        constexpr PrivateField<&SurvivalHorrorGameModeComponent::_session> kSurvivalHorrorField<struct Session>{};
        template <>
        constexpr PrivateField<&SurvivalHorrorGameModeComponent::_bag> kSurvivalHorrorField<struct Bag>{};
        template <>
        constexpr PrivateField<&SurvivalHorrorGameModeComponent::_itemBox> kSurvivalHorrorField<struct ItemBox>{};
        template <>
        constexpr PrivateField<&SurvivalHorrorGameModeComponent::_playerPosition> kSurvivalHorrorField<struct PlayerPosition>{};
    } // namespace

    /**
     * @struct SurvivalHorrorGameModeDevEntries
     * @brief `SurvivalHorrorGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SurvivalHorrorGameModeDevEntries final : DevEntryExtension<SurvivalHorrorGameModeDevEntries, SurvivalHorrorGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "SurvivalHorror.Dark", Tooltip = "1 while the player is in a dark room" )
        optional<bool> findInDarkness() const { return getSession().transformWith( getTarget(), &SurvivalHorrorGameModeComponent::isInDarkness ); }
        FUNCTION( Watch = "SurvivalHorror.Health", Tooltip = "Health of the player" )
        optional<float32> findHealth() const { return getSession().transform( &SurvivalHorrorSession::getHealth ); }
        FUNCTION( Watch = "SurvivalHorror.Sanity", Tooltip = "Sanity of the player" )
        optional<float32> findSanity() const { return getSession().has_value() ? optional<float32>{ ReflectedMethod<float32()>::call( getTarget(), "getSanity" ) } : nullopt; }
        FUNCTION( Watch = "SurvivalHorror.Battery", Tooltip = "Flashlight battery left" )
        optional<float32> findBattery() const { return getSession().has_value() ? optional<float32>{ ReflectedMethod<float32()>::call( getTarget(), "getBattery" ) } : nullopt; }
        FUNCTION( Watch = "SurvivalHorror.Hallucinating", Tooltip = "1 while the sanity is low enough to hallucinate" )
        optional<bool> findHallucinating() const { return getSession().transform( &SurvivalHorrorSession::isHallucinating ); }
        FUNCTION( Watch = "SurvivalHorror.Flashlight", Tooltip = "1 while the flashlight is on" )
        optional<bool> findFlashlightOn() const { return getSession().transform( &SurvivalHorrorSession::isFlashlightOn ); }
        FUNCTION( Watch = "SurvivalHorror.BagRows", Tooltip = "Rows of the bag grid" )
        int32 getBagRows() const { return kSurvivalHorrorField<Bag>.read( getTarget() ).getHeight(); }
        FUNCTION( Watch = "SurvivalHorror.HasItem", Tooltip = "How many of the item (key) the bag holds" )
        int32 getHeldCount( const hashed_string& itemID ) const { return kSurvivalHorrorField<Bag>.read( getTarget() ).getItemCount( itemID ); }
        /** @brief 아이템 상자에서 물건이 든 칸 수입니다. */
        FUNCTION( Watch = "SurvivalHorror.BoxItems", Tooltip = "Filled slots of the item box" )
        int32 countBoxItems() const
        {
            int32 count = 0;
            for ( int32 slot = 0; getItemBox().has_value() && slot < getItemBox()->getSlotCount(); ++slot )
            {
                count += getItemBox()->getSlot( slot ).isEmpty() ? 0 : 1;
            }
            return count;
        }
        /** @brief 아직 쓰러뜨리지 않은 괴물 수입니다. */
        FUNCTION( Watch = "SurvivalHorror.Monsters", Tooltip = "Monsters left" )
        int32 countMonsters() const
        {
            int32 count = 0;
            for ( size_t spot = 0; spot < getTarget().getStage()._listSpot.size(); ++spot )
            {
                count += getTarget().getStage()._listSpot[spot]._type == SurvivalHorrorInteractionPointType::Monster && getTarget().isSpotUsed( spot ) == false ? 1 : 0;
            }
            return count;
        }
        FUNCTION( Watch = "SurvivalHorror.PlayerX", Tooltip = "Absolute X of the player (m)" )
        float32 getPlayerX() const { return kSurvivalHorrorField<PlayerPosition>.read( getTarget() )._x; }
        FUNCTION( Watch = "SurvivalHorror.PlayerZ", Tooltip = "Absolute Z of the player (m)" )
        float32 getPlayerZ() const { return kSurvivalHorrorField<PlayerPosition>.read( getTarget() )._y; }

        // ---- 판 만들기(시나리오 · 개발 명령) ----
        [[nodiscard]] FUNCTION( DevCommand = "survivalhorror.hurt", Tooltip = "Take health and sanity from the player" )
        bool hurtPlayer( float32 health, float32 sanity )
        {
            const bool bNegative = health < 0.0f || sanity < 0.0f;
            if ( getTarget().isAcceptingInput() == false || bNegative )
                return false;
            kSurvivalHorrorField<Session>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).applyDamage( health ); // 다했는지는 다음 걸음의 `settle` 이 본다
            kSurvivalHorrorField<Session>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).loseSanity( sanity, hashed_string( "survivalhorror.hurt" ) );
            return true;
        }

    private:
        const optional<SurvivalHorrorSession>& getSession() const { return kSurvivalHorrorField<Session>.read( getTarget() ); }
        const optional<Inventory>&             getItemBox() const { return kSurvivalHorrorField<ItemBox>.read( getTarget() ); }
    };
} // namespace sw

#include "SurvivalHorrorGameModeDevEntries.cpp.gen.inl"
