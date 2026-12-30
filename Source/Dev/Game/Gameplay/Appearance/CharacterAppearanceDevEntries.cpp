#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceMeshPart.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCharacterAppearanceField{};
        template <>
        constexpr PrivateField<&CharacterAppearanceComponent::_state> kCharacterAppearanceField<struct State>{};
        template <>
        constexpr PrivateField<&CharacterAppearanceComponent::_surface> kCharacterAppearanceField<struct Surface>{};
        template <>
        constexpr PrivateField<&CharacterAppearanceComponent::_listSpawnedPart> kCharacterAppearanceField<struct SpawnedPart>{};
        template <>
        constexpr PrivateField<&CharacterAppearanceComponent::_bodyPart> kCharacterAppearanceField<struct BodyPart>{};
    } // namespace

    /**
     * @struct CharacterAppearanceDevEntries
     * @brief `CharacterAppearanceComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CharacterAppearanceDevEntries final : DevEntryExtension<CharacterAppearanceDevEntries, CharacterAppearanceComponent>
    {
        REFLECT_BODY();

        /**
         * @brief 한 번 이상 조립했고 예약한 조립도, 읽거나 짓거나 걸기를 기다리는 메시 조립도 없으면 true 입니다. 바꾼 외형이 다 걸렸다(시나리오의 조건 대기 · 감시 값).
         * @details 조립 횟수를 함께 본다. 스폰 직후(첫 조립 전)에도 예약 표시는 모두 꺼져 있어, 그것만 보면 기다림이 조립 전에 풀린다.
         */
        [[nodiscard]] FUNCTION( Watch = "Appearance.Idle", Tooltip = "1 when the appearance has assembled and no assembly or mesh build is scheduled or in flight" )
        bool isAssemblyIdle() const
        {
            return getTarget().getAssembleCount() > 0 && ReflectedFieldRead::read<bool>( getTarget(), "_bAssembleScheduled" ) == false && getTarget().meshAssembly().isAwaiting() == false;
        }
        /** @brief 마지막으로 조립한 프리셋 id 입니다(`getPresetID` 는 입히려는 값이라 조립 전에도 바뀐다). 조립 전이면 빈 글입니다. */
        FUNCTION( Watch = "Appearance.Preset", Tooltip = "Preset id the object's CharacterAppearanceComponent last assembled" )
        string getAssembledPresetID() const { return string( getState().getResolved()._presetID.view() ); }
        /** @brief 몸 표면 채널 @p channel 의 모든 영역 가운데 가장 큰 값입니다(머티리얼 스칼라와 같은 값). 표면 상태가 꺼졌거나 모르는 채널이면 값이 없다. */
        FUNCTION( Watch = "Appearance.SurfaceChannel", Tooltip = "Largest value of the body surface channel named key (Wet, Dirt, Blood...) over all regions" )
        optional<float32> findSurfaceChannelMax( string_view channel ) const
        {
            const hashed_string channelName( channel );
            for ( const SurfaceChannelDef& def : getTarget().surface().getState().getChannels() )
            {
                if ( def._name == channelName )
                    return getTarget().surface().getState().computeMaxValue( channelName );
            }
            return nullopt; // 표면 상태가 꺼졌거나(채널 없음) 모르는 채널이다
        }
        /** @brief 해석한 외형에서 주인 @p owner(칸 · 꾸미기 매개변수, 예: `Hair` · `Head`)의 부품 수입니다. 규칙의 숨김(투구가 머리카락을 감춤)이 뺀 부품은 세지 않는다. */
        FUNCTION( Watch = "Appearance.PartCount", Tooltip = "Resolved parts whose owner (slot or customization parameter) is key - parts a rule hid are not counted" )
        uint32 countResolvedParts( string_view owner ) const
        {
            const hashed_string ownerName( owner );
            uint32              count = 0;
            for ( const ResolvedPart& part : getState().getResolved()._listPart )
            {
                count += part._owner == ownerName ? 1u : 0u;
            }
            return count;
        }
        /** @brief 해석한 외형이 칸 @p slot 에 입힌 아이템 id 입니다(부품을 내지 않는 아이템도 든다). 빈 칸이면 `(empty)` 입니다. */
        FUNCTION( Watch = "Appearance.SlotItem", Tooltip = "Item the assembled appearance wears in the slot named by key ('(empty)' when the slot is empty)" )
        string describeSlotItem( const hashed_string& slot ) const
        {
            // 부품이 아니라 해석의 슬롯 목록을 본다. 부품을 내지 않는 아이템(몸 채널만 바꾸는 굽 신발)도 낀 것이다.
            const hashed_string itemID = getState().getResolved().findSlotItem( slot );
            return itemID.empty() ? string( "(empty)" ) : string( itemID.c_str() );
        }
        /** @brief 몸 표면 채널 @p channel 을 모든 영역에서 @p value 로 정합니다(0..최댓값으로 자른다). 표면 상태가 꺼졌거나 모르는 채널이면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "surface.set", Tooltip = "Set a body surface channel (Wet, Dirt, Blood...) of an object's appearance in every region" )
        bool setSurfaceChannel( const hashed_string& channel, float32 value )
        {
            if ( getTarget().surface().isActive() == false )
                return false;
            CharacterSurfaceState& state = kCharacterAppearanceField<Surface>.edit( getTarget() ).getState();
            bool                   bSet  = true;
            for ( uint32 region = 0; region < state.getRegionCount(); ++region )
            {
                bSet = state.setRegionValue( region, channel, value ) && bSet;
            }
            return bSet;
        }
        /** @brief 합친 메시의 구간 수입니다(몸 구간 + 합친 부품 하나씩). 합치지 않았으면 0 입니다. 진단과 감시 값에 씁니다. */
        FUNCTION( Watch = "Appearance.MergedSections", Tooltip = "Sections of the merged body mesh (the body's own plus one per merged part); 0 when the parts are not merged" )
        uint32 getMergedSectionCount() const
        {
            if ( getTarget().meshAssembly().isMergedApplied() == false || kCharacterAppearanceField<BodyPart>.read( getTarget() ) < 0 )
                return 0;
            const size_t bodySectionCount = getState().getResolved()._listPart[static_cast<size_t>( kCharacterAppearanceField<BodyPart>.read( getTarget() ) )]._listSection.size();
            size_t       count            = bodySectionCount > 0 ? bodySectionCount : 1u; // 몸의 조각
            for ( const auto& spawned : kCharacterAppearanceField<SpawnedPart>.read( getTarget() ) )
            {
                if ( spawned._bMerged == SW_TRUE )
                    count += spawned._listSection.size();
            }
            return static_cast<uint32>( count );
        }

    private:
        const CharacterAppearanceState& getState() const { return kCharacterAppearanceField<State>.read( getTarget() ); }
    };
} // namespace sw

#include "CharacterAppearanceDevEntries.cpp.gen.inl"
