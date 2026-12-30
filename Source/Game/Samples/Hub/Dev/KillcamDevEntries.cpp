#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/KillcamComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kKillcamField{};
        template <>
        constexpr PrivateField<&KillcamComponent::_listShot> kKillcamField<struct Shot>{};
        template <>
        constexpr PrivateField<&KillcamComponent::_boneCount> kKillcamField<struct BoneCount>{};
        template <>
        constexpr PrivateField<&KillcamComponent::_brokenCount> kKillcamField<struct BrokenCount>{};
    } // namespace

    /**
     * @struct KillcamDevEntries
     * @brief `KillcamComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct KillcamDevEntries final : DevEntryExtension<KillcamDevEntries, KillcamComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Killcam.ShotCount", Tooltip = "Shots the first killcam keeps" )
        uint32 getShotCount() const { return static_cast<uint32>( getShot().size() ); }
        /** @brief 가장 최근 기록의 명중 수입니다(관통탄이면 2 이상). */
        FUNCTION( Watch = "Killcam.LastHitCount", Tooltip = "Hits of the most recent recorded shot (2 or more for a piercing shot)" )
        uint32 getLastHitCount() const { return getShot().empty() ? 0u : static_cast<uint32>( getShot().back().getHits().size() ); }
        /** @brief 지금 재생 순간의 단계입니다(재생 중이 아니면 Done). */
        FUNCTION( Watch = "Killcam.Phase", Tooltip = "KillcamPhase name of the first killcam replay" )
        KillcamPhase getPhase() const { return getTarget().getPose()._phase; }
        FUNCTION( Watch = "Shooter.XrayBoneCount", Tooltip = "Bones the X-ray view shows now (0 when it is not shown)" )
        int32 getBoneCount() const { return kKillcamField<BoneCount>.read( getTarget() ); }
        FUNCTION( Watch = "Shooter.XrayBrokenCount", Tooltip = "Bones the bullet broke in the X-ray view shown now" )
        int32 getBrokenCount() const { return kKillcamField<BrokenCount>.read( getTarget() ); }

    private:
        const vector<KillcamShot>& getShot() const { return kKillcamField<Shot>.read( getTarget() ); }
    };
} // namespace sw

#include "KillcamDevEntries.cpp.gen.inl"
