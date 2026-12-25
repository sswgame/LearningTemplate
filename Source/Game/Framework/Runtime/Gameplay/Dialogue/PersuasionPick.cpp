#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/PersuasionPick.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"

namespace sw
{
    namespace
    {
        struct PersuasionPickInternal
        {
            static constexpr int32 kUsedMask = ( 1 << PersuasionPick::kApproachCount ) - 1;

            static ActionResult runPick( ActionContext& context, const PersuadePickParams& params )
            {
                GameFlags* pFlags = context._world.find<GameFlagsWriteContextKey>();
                if ( pFlags == nullptr )
                    return ActionResult::Failed;
                const optional<PersuasionPick> picked = PersuasionPick::make( pFlags->getFlag( params._round ), params._approach );
                if ( picked.has_value() == false )
                    return ActionResult::Failed; // 이번 판에 이미 쓴 접근은 호감을 바꾸지 않는다
                pFlags->setFlag( params._round, picked->_round );
                const int32 disposition = pFlags->addFlag( params._disposition, params._reaction * picked->_share );
                pFlags->setFlag( params._disposition, MathUtil::clamp( disposition, -PersuasionPick::kDispositionSpan, PersuasionPick::kDispositionSpan ) );
                return ActionResult::Succeeded;
            }
        };
    } // namespace

    optional<PersuasionPick> PersuasionPick::make( int32 round, PersuasionApproach approach )
    {
        const int32 approachIndex = static_cast<int32>( approach );
        const int32 bit           = 1 << approachIndex;
        const int32 usedMask      = round & PersuasionPickInternal::kUsedMask;
        if ( ( usedMask & bit ) != 0 )
            return nullopt;
        const int32 pickCount = round >> kApproachCount;
        const int32 nextMask  = ( usedMask | bit ) == PersuasionPickInternal::kUsedMask ? 0 : ( usedMask | bit );

        PersuasionPick result;
        result._share = kApproachCount - ( approachIndex + pickCount ) % kApproachCount;
        result._round = ( ( pickCount + 1 ) << kApproachCount ) | nextMask;
        return result;
    }

    SW_GAME_ACTION( PersuadePick, "persuade.pick", PersuadePickParams, &PersuasionPickInternal::runPick );
} // namespace sw
