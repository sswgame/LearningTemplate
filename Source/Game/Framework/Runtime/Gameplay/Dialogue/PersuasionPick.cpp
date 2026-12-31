#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/PersuasionPick.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `persuade.pick` 의 칸입니다. */
    REFLECT()
    struct PersuadePickParams
    {
        REFLECT_BODY();

        PROPERTY( Required, FlagUse = "Set", Tooltip = "Flag that holds the listener's disposition" )
        FlagName _disposition{};
        PROPERTY( Required, FlagUse = "ReadSet", Tooltip = "Flag that holds the persuasion round" )
        FlagName _round{};
        PROPERTY( Required, Tooltip = "Approach the player takes" )
        PersuasionApproach _approach{ PersuasionApproach::Admire };
        PROPERTY( Min = -2, Max = 2, Tooltip = "How the listener takes this approach" )
        int32 _reaction{ 1 };
    };

    namespace
    {
        constexpr int32 kUsedMask = ( 1 << PersuasionPick::kApproachCount ) - 1;

        ActionResult runPersuadePick( ActionContext& context, const PersuadePickParams& params )
        {
            GameFlags* const pRoundFlags       = GameConditions::findWritableFlags( context._world, params._round );
            GameFlags* const pDispositionFlags = GameConditions::findWritableFlags( context._world, params._disposition );
            if ( pRoundFlags == nullptr || pDispositionFlags == nullptr )
                return ActionResult::Failed;
            const optional<PersuasionPick> picked = PersuasionPick::make( pRoundFlags->getFlag( params._round ), params._approach );
            if ( picked.has_value() == false )
                return ActionResult::Failed; // 이번 판에 이미 쓴 접근은 호감을 바꾸지 않는다
            pRoundFlags->setFlag( params._round, picked->_round );
            const int32 disposition = pDispositionFlags->addFlag( params._disposition, params._reaction * picked->_share );
            pDispositionFlags->setFlag( params._disposition, MathUtil::clamp( disposition, -PersuasionPick::kDispositionSpan, PersuasionPick::kDispositionSpan ) );
            return ActionResult::Succeeded;
        }
    } // namespace

    optional<PersuasionPick> PersuasionPick::make( int32 round, PersuasionApproach approach )
    {
        const int32 approachIndex = static_cast<int32>( approach );
        const int32 bit           = 1 << approachIndex;
        const int32 usedMask      = round & kUsedMask;
        if ( ( usedMask & bit ) != 0 )
            return nullopt;
        const int32 pickCount = round >> kApproachCount;
        const int32 nextMask  = ( usedMask | bit ) == kUsedMask ? 0 : ( usedMask | bit );

        optional<PersuasionPick> result{ std::in_place };
        result->_share = kApproachCount - ( approachIndex + pickCount ) % kApproachCount;
        result->_round = ( ( pickCount + 1 ) << kApproachCount ) | nextMask;
        return result;
    }

    SW_GAME_ACTION( PersuadePick, "persuade.pick", PersuadePickParams, &runPersuadePick );
} // namespace sw

#include "PersuasionPick.cpp.gen.inl"
