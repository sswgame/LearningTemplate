#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationNetSessionComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kPairedAnimationNetField{};
        template <>
        constexpr PrivateField<&PairedAnimationNetSessionComponent::_client> kPairedAnimationNetField<struct Client>{};
    } // namespace

    /**
     * @struct PairedAnimationNetSessionDevEntries
     * @brief `PairedAnimationNetSessionComponent` 의 감시 값입니다. 읽는 것은 개발 도구뿐이다.
     */
    REFLECT()
    struct PairedAnimationNetSessionDevEntries final : DevEntryExtension<PairedAnimationNetSessionDevEntries, PairedAnimationNetSessionComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "PairedAnimationNet.Restored", Tooltip = "Server session states this client restored (a late join and a correction count too)" )
        uint32 getRestoredCount() const { return getStats()._appliedCount; }
        FUNCTION( Watch = "PairedAnimationNet.Rejected", Tooltip = "Server session states this client could not restore (asset, role count or participant mismatch)" )
        uint32 getRejectedCount() const { return getStats()._rejectedCount; }

    private:
        const PairedAnimationReplicationStats& getStats() const { return kPairedAnimationNetField<Client>.read( getTarget() ).getStats(); }
    };
} // namespace sw

#include "PairedAnimationNetSessionDevEntries.cpp.gen.inl"
