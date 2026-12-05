#include "pch.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/RandomMix.h"

#include "Engine/Behavior/ActionRegistry.h"
#include "Engine/Behavior/ConditionRegistry.h"
#include "Engine/Behavior/FlagRegistry.h"
#include "Engine/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct GameConditionsInternal
        {
            static constexpr uint32 kChanceSalt = 0x5c4ed01eu; ///< 스케줄의 저장 · 재생 결과를 지키려면 바꾸지 않는다

            static float64 readFlag( const GameplayContext& context, const ConditionNameArgument& args )
            {
                const GameFlags* pFlags = context.find<GameFlagsSlot>();
                return pFlags != nullptr ? static_cast<float64>( pFlags->getFlag( args._name ) ) : 0.0;
            }

            static bool hasTag( const GameplayContext& context, const ConditionTagArgument& args )
            {
                const TagContainer* pSubject = context.find<SubjectTagsSlot>();
                const TagContainer* pWorld   = context.find<WorldTagsSlot>();
                const bool          bSubject = pSubject != nullptr && pSubject->hasTag( args._tag );
                const bool          bWorld   = pWorld != nullptr && pWorld->hasTag( args._tag );
                return bSubject || bWorld;
            }

            static bool rollChance( const GameplayContext& context, const ConditionNumberArgument& args )
            {
                return RandomMix::toUnitFloat( context.getSeed() ) < args._value; // 식이 호출 자리 번호를 섞은 씨앗을 넘긴다 — 한 식의 chance 둘은 독립 굴림이다
            }

            static bool hasBodyShape( const GameplayContext& context, const ConditionNameListArgs& args )
            {
                const hashed_string* pShape = context.find<BodyShapeSlot>();
                return pShape != nullptr && VectorUtil::contains( args._listName, *pShape );
            }

            static bool hasBodyType( const GameplayContext& context, const ConditionNameListArgs& args )
            {
                const hashed_string* pType = context.find<BodyTypeSlot>();
                return pType != nullptr && VectorUtil::contains( args._listName, *pType );
            }

            static ActionResult runSetFlag( ActionContext& context, const GameFlagSetParams& params )
            {
                GameFlags* pFlags = context._world.find<GameFlagsWriteSlot>();
                if ( pFlags == nullptr )
                    return ActionResult::Failed;
                pFlags->setFlag( params._flag, params._value );
                return ActionResult::Succeeded;
            }

            static ActionResult runAddFlag( ActionContext& context, const GameFlagAddParams& params )
            {
                GameFlags* pFlags = context._world.find<GameFlagsWriteSlot>();
                if ( pFlags == nullptr )
                    return ActionResult::Failed;
                (void)pFlags->addFlag( params._flag, params._delta ); // 새 값은 쓰지 않는다
                return ActionResult::Succeeded;
            }

            static ActionResult runEvent( ActionContext& /*context*/, const GameEventParams& /*params*/ )
            {
                return ActionResult::Succeeded; // 실행기가 호출 글을 알림으로 내보낸다 — 이 동작 자체는 세계를 바꾸지 않는다
            }

            /** @brief 쓰는 플래그 이름 @p flag 를 선언 표와 대조합니다. 조건식의 `flag(x)` 와 같은 판정이라, 오타가 아무도 읽지 않는 플래그로 조용히 쓰이지 않는다. */
            static void validateDeclaredFlag( const hashed_string& flag, ValidationContext& context )
            {
                if ( FlagRegistry::isDeclared( flag.view() ) == false )
                    context.addError( "FlagRegistry.Undeclared", "flag '%#' is not declared in any mounted pack's data/flags.xml", flag.c_str() );
            }
        };
    } // namespace

    void GameFlagSetParams::validateFlag( ValidationContext& context ) const
    {
        GameConditionsInternal::validateDeclaredFlag( _flag, context );
    }

    void GameFlagAddParams::validateFlag( ValidationContext& context ) const
    {
        GameConditionsInternal::validateDeclaredFlag( _flag, context );
    }

    bool ActionValues::set( const hashed_string& name, float32 value )
    {
        for ( uint32 index = 0; index < _count; ++index )
        {
            if ( _arrName[index] == name )
            {
                _arrValue[index] = value;
                return true;
            }
        }
        if ( _count >= kCapacity )
            return false;
        _arrName[_count]  = name;
        _arrValue[_count] = value;
        ++_count;
        return true;
    }

    optional<float32> ActionValues::find( const hashed_string& name ) const
    {
        for ( uint32 index = 0; index < _count; ++index )
        {
            if ( _arrName[index] == name )
                return _arrValue[index];
        }
        return nullopt;
    }

    uint32 GameConditions::makeSeed( int32 first, int32 second )
    {
        return RandomMix::hashCoord( first, second, GameConditionsInternal::kChanceSalt );
    }

    SW_CONDITION( flag, ConditionNameArgument, &GameConditionsInternal::readFlag );
    SW_CONDITION( tag, ConditionTagArgument, &GameConditionsInternal::hasTag );
    SW_CONDITION( chance, ConditionNumberArgument, &GameConditionsInternal::rollChance );
    SW_CONDITION( bodyShape, ConditionNameListArgs, &GameConditionsInternal::hasBodyShape );
    SW_CONDITION( bodyType, ConditionNameListArgs, &GameConditionsInternal::hasBodyType );

    SW_GAME_ACTION( FlagSet, "flag.set", GameFlagSetParams, &GameConditionsInternal::runSetFlag );
    SW_GAME_ACTION( FlagAdd, "flag.add", GameFlagAddParams, &GameConditionsInternal::runAddFlag );
    SW_GAME_ACTION( GameEvent, "event", GameEventParams, &GameConditionsInternal::runEvent );
} // namespace sw
