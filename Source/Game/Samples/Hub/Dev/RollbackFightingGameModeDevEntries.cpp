#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Fighting/RollbackFightingGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kRollbackFightingField{};
        template <>
        constexpr PrivateField<&RollbackFightingGameModeComponent::_rollback> kRollbackFightingField<struct Rollback>{};
    } // namespace

    /**
     * @struct RollbackFightingGameModeDevEntries
     * @brief `RollbackFightingGameModeComponent` 의 개발 명령 · 감시 값입니다. 두 프로세스 시나리오가 판정한다.
     */
    REFLECT()
    struct RollbackFightingGameModeDevEntries final : DevEntryExtension<RollbackFightingGameModeDevEntries, RollbackFightingGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 롤백 세션이 돌린 프레임 수입니다. 롤백 대전이 아니면 값이 없습니다. */
        FUNCTION( Watch = "FightingRollback.Frame", Tooltip = "Frame the rollback match reached (no value outside a network match)" )
        optional<int32> findRollbackFrame() const { return getRollback().isActive() ? optional<int32>( getRollback().getSession().getFrame() ) : nullopt; }
        /** @brief 이 프로세스가 맡은 플레이어입니다(0 서버, 1 클라이언트). 롤백 대전이 아니면 값이 없습니다. */
        FUNCTION( Watch = "FightingRollback.Player", Tooltip = "Player this process runs in the network match (0 host, 1 client; no value outside one)" )
        optional<int32> findRollbackPlayer() const { return getRollback().isActive() ? optional<int32>( getRollback().getLocalPlayer() ) : nullopt; }
        /** @brief 이 프로세스의 판을 상대와 한 번 갈라놓습니다(서버의 정정을 테스트한다). 롤백 대전이 아니면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "rollback.corrupt", Tooltip = "Make this process's rollback match diverge once so the host has to correct it" )
        bool corruptState()
        {
            if ( getRollback().isActive() == false )
                return false;
            kRollbackFightingField<Rollback>.edit( getTarget() ).requestCorrupt();
            return true;
        }

    private:
        const FightingRollbackSession& getRollback() const { return kRollbackFightingField<Rollback>.read( getTarget() ); }
    };
} // namespace sw

#include "RollbackFightingGameModeDevEntries.cpp.gen.inl"
