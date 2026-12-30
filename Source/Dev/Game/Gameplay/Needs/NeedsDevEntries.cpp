#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kNeedsField{};
        template <>
        constexpr PrivateField<&NeedsComponent::_needs> kNeedsField<struct Needs>{};
        template <>
        constexpr PrivateField<&NeedsComponent::_actionCount> kNeedsField<struct ActionCount>{};
    } // namespace

    /**
     * @struct NeedsDevEntries
     * @brief `NeedsComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct NeedsDevEntries final : DevEntryExtension<NeedsDevEntries, NeedsComponent>
    {
        REFLECT_BODY();

        /** @brief 수치 하나를 비율 @p ratio 로 바로 둡니다(시나리오 · 확인용). 표가 없거나 없는 수치면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "needs.set", Tooltip = "Set a need (hunger, weight...) of an object to a ratio of its maximum" )
        bool setNeedRatio( const hashed_string& needID, float32 ratio )
        {
            const NeedCatalog* pCatalog = ReflectedMethod<const NeedCatalog*()>::call( getTarget(), "findUsableCatalog" );
            const NeedDef*     pDef     = pCatalog != nullptr ? pCatalog->findNeed( needID ) : nullptr;
            if ( pDef == nullptr )
                return false;
            kNeedsField<Needs>.edit( getTarget() ).setValue( *pCatalog, needID, pDef->_max * ratio );
            ReflectedMethod<void( const NeedCatalog&, TickContext* )>::call( getTarget(), "applyBodyChannels", *pCatalog, nullptr );
            return true;
        }
        FUNCTION( Watch = "Needs.ActionCount", Tooltip = "Actions applied to the needs since the start" )
        int32 getActionCount() const { return kNeedsField<ActionCount>.read( getTarget() ); }
    };
} // namespace sw

#include "NeedsDevEntries.cpp.gen.inl"
