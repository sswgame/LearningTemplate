#include "pch.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionRegistry.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Condition/IGameFlagsOwner.h"

namespace sw
{
    /**
     * @brief 확률 하나를 받는 조건의 칸입니다(`chance(0.5)`). 0 ~ 1 밖이면 식 컴파일이 실패한다.
     * @details 백분율로 적은 `chance(50)` 은 늘 참, `chance(-1)` 은 늘 거짓인 조건이 되어 오류 없이 지나갔다(유니티 `Random.value` 비교 · 언리얼 확률 칸의 0..1 메타처럼 범위를 칸에 둔다).
     */
    REFLECT()
    struct ConditionChanceParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _value{ 0.0f };
    };

    /** @brief 플래그 하나를 받는 조건의 칸입니다(`flag(hasKey)`, 그냥 이름 `hasKey`). 칸이 `FlagName` 이라 선언 표에 없는 이름은 실행기의 이름 표와 상관없이 컴파일 오류다. */
    REFLECT()
    struct ConditionFlagParams
    {
        REFLECT_BODY();

        PROPERTY( Required, FlagUse = "Read" )
        FlagName _flag{};
    };

    /** @brief `flag.set` 의 칸입니다. 값 0 은 지우기입니다(`GameFlags` 규칙). */
    REFLECT()
    struct GameFlagSetParams
    {
        REFLECT_BODY();

        PROPERTY( Required, FlagUse = "Set", Tooltip = "Flag name" )
        FlagName _flag{};
        PROPERTY( Tooltip = "Value; 0 clears the flag" )
        int32 _value{ 1 };
    };

    /** @brief `flag.add` 의 칸입니다. */
    REFLECT()
    struct GameFlagAddParams
    {
        REFLECT_BODY();

        PROPERTY( Required, FlagUse = "Set", Tooltip = "Flag name" )
        FlagName _flag{};
        PROPERTY( Tooltip = "Amount to add" )
        int32 _delta{ 1 };
    };

    /** @brief `event` 의 칸입니다. 실행기의 알림(대화의 `registerDialogueEvent`)으로만 나가고 세계를 바꾸지 않습니다. */
    REFLECT()
    struct GameEventParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Name the game listens for" )
        hashed_string _event{};
    };

    namespace
    {
        struct GameConditionsInternal
        {
            static constexpr uint32 kChanceSalt = 0x5c4ed01eu; ///< 스케줄의 저장 · 재생 결과를 지키려면 바꾸지 않는다

            /** @brief 소유자 @p owner 에서 @p flag 의 표를 문맥의 주체로 찾습니다. 파티 · 플레이어 플래그인데 주체가 없으면 누구의 몫인지 정할 수 없어 오류입니다. */
            static GameFlags* findScoped( IGameFlagsOwner& owner, const GameplayContext& context, const FlagName& flag )
            {
                const GameObject* const pSubject = context.find<FlagSubjectContextKey>();
                GameFlags* const        pFlags   = owner.findScopedFlags( flag, pSubject );
                if ( pFlags != nullptr || pSubject != nullptr )
                    return pFlags;
                const optional<FlagScope> scope = FlagRegistry::findScope( flag );
                if ( scope.has_value() && *scope != FlagScope::World )
                    SW_LOG_ERROR_ID( "GameConditions.FlagWithoutSubject", "플래그 '%#' 는 파티 · 플레이어의 몫인데 주체 없이 물었다 - 읽지도 쓰지도 않는다. 선언의 scope 를 World 로 하거나 주체를 넣는다", flag.getString() );
                return nullptr;
            }

            static float64 readFlag( const GameplayContext& context, const ConditionFlagParams& args )
            {
                const GameFlags* pFlags = GameConditions::findFlags( context, args._flag );
                return pFlags != nullptr ? static_cast<float64>( pFlags->getFlag( args._flag ) ) : 0.0;
            }

            static bool hasTag( const GameplayContext& context, const ConditionTagParams& args )
            {
                const TagContainer* pSubject = context.find<SubjectTagsSlot>();
                const TagContainer* pWorld   = context.find<WorldTagsSlot>();
                const bool          bSubject = pSubject != nullptr && pSubject->hasTag( args._tag );
                const bool          bWorld   = pWorld != nullptr && pWorld->hasTag( args._tag );
                return bSubject || bWorld;
            }

            static bool rollChance( const GameplayContext& context, const ConditionChanceParams& args )
            {
                return RandomMix::toUnitFloat( context.getSeed() ) < args._value; // 식이 호출 자리 번호를 섞은 씨앗을 넘긴다 — 한 식의 chance 둘은 독립 굴림이다
            }

            static bool hasBodyShape( const GameplayContext& context, const ConditionNameListParams& args )
            {
                const hashed_string* pShape = context.find<BodyShapeContextKey>();
                return pShape != nullptr && VectorUtil::contains( args._listName, *pShape );
            }

            static bool hasBodyType( const GameplayContext& context, const ConditionNameListParams& args )
            {
                const hashed_string* pType = context.find<BodyTypeContextKey>();
                return pType != nullptr && VectorUtil::contains( args._listName, *pType );
            }

            static ActionResult runSetFlag( ActionContext& context, const GameFlagSetParams& params )
            {
                GameFlags* pFlags = GameConditions::findWritableFlags( context._world, params._flag );
                if ( pFlags == nullptr )
                    return ActionResult::Failed;
                pFlags->setFlag( params._flag, params._value );
                return ActionResult::Succeeded;
            }

            static ActionResult runAddFlag( ActionContext& context, const GameFlagAddParams& params )
            {
                GameFlags* pFlags = GameConditions::findWritableFlags( context._world, params._flag );
                if ( pFlags == nullptr )
                    return ActionResult::Failed;
                (void)pFlags->addFlag( params._flag, params._delta ); // 새 값은 쓰지 않는다
                return ActionResult::Succeeded;
            }

            static ActionResult runEvent( ActionContext& /*context*/, const GameEventParams& /*params*/ )
            {
                return ActionResult::Succeeded; // 실행기가 호출 글을 알림으로 내보낸다 — 이 동작 자체는 세계를 바꾸지 않는다
            }
        };
    } // namespace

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

    void GameConditions::fillFlags( const GameObjectManager* pManager, const GameObject* pSubject, GameplayContext& outContext )
    {
        IGameFlagsOwner* const pOwner = IGameFlagsOwner::findOpenOwner( pManager );
        outContext.set<GameFlagsContextKey>( pOwner != nullptr ? pOwner->findOpenFlags( FlagScope::World, nullptr ) : nullptr );
        outContext.set<FlagOwnerContextKey>( pOwner );
        outContext.set<FlagSubjectContextKey>( pSubject );
    }

    void GameConditions::fillWritableFlags( const GameObjectManager* pManager, const GameObject* pSubject, GameplayContext& outContext )
    {
        fillFlags( pManager, pSubject, outContext );
        IGameFlagsOwner* const pOwner = IGameFlagsOwner::findWritableOwner( pManager );
        outContext.set<GameFlagsWriteContextKey>( pOwner != nullptr ? pOwner->findOpenFlags( FlagScope::World, nullptr ) : nullptr );
    }

    const GameFlags* GameConditions::findFlags( const GameplayContext& context, const FlagName& flag )
    {
        IGameFlagsOwner* const pOwner = context.find<FlagOwnerContextKey>();
        return pOwner != nullptr ? GameConditionsInternal::findScoped( *pOwner, context, flag ) : context.find<GameFlagsContextKey>();
    }

    GameFlags* GameConditions::findWritableFlags( const GameplayContext& context, const FlagName& flag )
    {
        GameFlags* const       pWorldFlags = context.find<GameFlagsWriteContextKey>();
        IGameFlagsOwner* const pOwner      = context.find<FlagOwnerContextKey>();
        const bool             bScoped     = pWorldFlags != nullptr && pOwner != nullptr;
        return bScoped ? GameConditionsInternal::findScoped( *pOwner, context, flag ) : pWorldFlags;
    }

    SW_CONDITION( flag, ConditionFlagParams, &GameConditionsInternal::readFlag );
    SW_CONDITION( tag, ConditionTagParams, &GameConditionsInternal::hasTag );
    SW_CONDITION( chance, ConditionChanceParams, &GameConditionsInternal::rollChance );
    SW_CONDITION( bodyShape, ConditionNameListParams, &GameConditionsInternal::hasBodyShape );
    SW_CONDITION( bodyType, ConditionNameListParams, &GameConditionsInternal::hasBodyType );

    SW_GAME_ACTION( FlagSet, "flag.set", GameFlagSetParams, &GameConditionsInternal::runSetFlag );
    SW_GAME_ACTION( FlagAdd, "flag.add", GameFlagAddParams, &GameConditionsInternal::runAddFlag );
    SW_GAME_ACTION( GameEvent, "event", GameEventParams, &GameConditionsInternal::runEvent );
} // namespace sw

#include "GameConditions.cpp.gen.inl"
