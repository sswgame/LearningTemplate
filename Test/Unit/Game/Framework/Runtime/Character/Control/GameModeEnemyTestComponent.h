/**
 * @file GameModeEnemyTestComponent.h
 * @brief 디렉터 리플레이 키 테스트(`TestGameModeReplayKey.cpp`)가 다는 디렉터입니다. 상태의 적 목록대로 바디 있는 적을 `spawnPrefab` 으로 세운다(개발 구성만 코드젠).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 디렉터가 세운 몸의 상태를 보는 테스트가 적 프리팹에 다는 컴포넌트입니다. 틱마다 바뀌는 수를 코덱만 싣는다(PROPERTY 가 아니라 씬 섹션 · 리플렉션 상태 칸에 없다).
     * @details 다음 값이 지금 값에 따라 달라져, 되돌린 몸이 처음 값에서 다시 세면 다음 틱부터 갈린다.
     */
    REFLECT( HideInMenu )
    struct GameModeBodyCounterTestComponent : public Component
    {
        REFLECT_BODY();
        PROPERTY( CustomSave )
        uint32 _tickCount{ 0 };

        explicit GameModeBodyCounterTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onTick( TickContext& context ) override
        {
            Component::onTick( context );
            _tickCount += 1 + _tickCount % 3;
        }

        /** @brief 풀이 받는 몸(`PrefabPoolPolicy`)이라 스폰 상태로 되돌릴 줄 안다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override
        {
            _tickCount = 0;
            return SpawnStateReset::Reset;
        }

        SW_DECLARE_STATE_IO( StateReadMode::InPlace )
        {
            io.header( StateFormatDesc{ "TGBC" } );
            io.value( _tickCount );
        }

        /** @brief 세운 쪽이 몸을 꾸미며 넣는 값입니다(`launch` · 프리셋처럼 코덱 칸을 덮는다). */
        static constexpr uint32 kPresetCount = 7;
        /** @brief @p pBody 의 수를 꾸미기 값으로 덮습니다. 수 컴포넌트가 없으면 아무것도 하지 않는다. */
        static void decorate( GameObject* pBody )
        {
            GameModeBodyCounterTestComponent* const pCounter = pBody != nullptr ? pBody->getComponent<GameModeBodyCounterTestComponent>() : nullptr;
            if ( pCounter != nullptr )
                pCounter->_tickCount = kPresetCount;
        }
    };

    /**
     * @brief 디렉터가 아닌 주인(외형 부품 · 절단 조각 · 플레이어 몸을 세우는 쪽)의 모양입니다. 시작할 때 몸 하나를 파생으로 세우고(`Component::spawnChild`) 꾸민다.
     * @details 몸 상태를 싣지 않는다. 키 복원이 이 주인을 다시 시작하면 같은 열쇠로 다시 세우고, 몸 상태는 상태 코덱이 이 오브젝트의 바이트로 실어 꾸미기 뒤에 입힌다.
     */
    REFLECT( HideInMenu )
    struct DerivedOwnerTestComponent : public Component
    {
        REFLECT_BODY();
        PROPERTY()
        string           _bodyPrefab{}; ///< 세울 몸 프리팹(씬에 실려 복원한 주인도 같은 것을 세운다)
        GameObjectHandle _body{};

        explicit DerivedOwnerTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onBeginPlay() override; // 몸체는 테스트 .cpp(`TestGameModeReplayKey.cpp`) — 이 헤더가 프리팹 캐시를 끌지 않게
    };

    /**
     * @brief 판을 열면 적 하나를 세우고, `addEnemy` 마다 하나씩 더 세우는 디렉터입니다. 적은 상태(`_listEnemyNumber`)에서 다시 세우는 모습이다.
     * @details 적마다 단조 스폰 번호를 상태에 싣고 그 번호를 짝 열쇠로 준다. `removeEnemy` 는 지운 칸을 맨 끝 원소로 메워(swap-and-pop) 상태 차례가 세운 차례와 달라진다.
     *          `spawnEffect` 는 바디 없는 효과를 세운다. 복원은 효과를 다시 세우지 않으므로, 효과가 적 사이에 서도 적의 짝이 밀리지 않아야 한다.
     *          `_controllerPrefab` 을 주면 적마다 조종자 오브젝트를 다른 종류의 열쇠로 하나 더 세운다(아레나의 유닛 몸 + 적 AI 조종자 모양). `_pool` 이 0 보다 크면 둘 다 풀로 받는다.
     */
    REFLECT( HideInMenu )
    struct GameModeEnemyTestComponent : public GameModeComponent
    {
        REFLECT_BODY();

        static constexpr uint32 kEnemySpawnType      = 0;
        static constexpr uint32 kEffectSpawnType     = 1;
        static constexpr uint32 kControllerSpawnType = 2;

        PROPERTY( RuntimeState )
        vector<uint32> _listEnemyNumber{}; ///< 살아 있는 적의 스폰 번호(상태 차례, 지우면 맨 끝 원소가 그 칸을 메운다)
        PROPERTY( RuntimeState )
        uint32 _nextEnemyNumber{ 1 }; ///< 다음 적의 스폰 번호(늘기만 한다)
        PROPERTY()
        string _enemyPrefab{}; ///< 바디 있는 적 프리팹(씬에 실려 복원한 디렉터도 같은 것을 세운다)
        PROPERTY()
        string _effectPrefab{}; ///< 바디 없는 효과 프리팹
        PROPERTY()
        string _controllerPrefab{}; ///< 적마다 세우는 조종자 프리팹(비면 세우지 않는다)
        PROPERTY()
        PrefabPoolPolicy         _pool{};           ///< 적 · 조종자를 받는 풀(0 이면 매번 스폰)
        vector<GameObjectHandle> _listEnemy{};      ///< 세운 적(`_listEnemyNumber` 와 같은 칸)
        vector<GameObjectHandle> _listController{}; ///< 세운 조종자(`_listEnemy` 와 같은 칸)
        PROPERTY()
        uint8                  _bDecorateBody  : 1; ///< 세운 적의 수를 꾸미기 값으로 덮는다(`GameModeBodyCounterTestComponent::decorate`)
        uint8                  _bEffectPending : 1;
        [[maybe_unused]] uint8 _reserved       : 6;

        explicit GameModeEnemyTestComponent( GameObject& owner )
            : GameModeComponent{ owner }
        , _bDecorateBody{ SW_FALSE }
            , _bEffectPending{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        /** @brief 적을 하나 더합니다. 틱 밖이면 그 자리에서 세운다. */
        void addEnemy()
        {
            _listEnemyNumber.push_back( _nextEnemyNumber++ );
            scheduleFlush();
        }
        /** @brief @p index 칸의 적을 지우고 그 칸을 맨 끝 적으로 메웁니다(swap-and-pop). */
        void removeEnemy( size_t index )
        {
            GameObjectManager* const pManager = findMutableManager();
            if ( pManager != nullptr && index < _listEnemy.size() )
                destroySpawned( *pManager, _listEnemy[index] );
            _listEnemyNumber[index] = _listEnemyNumber.back();
            _listEnemyNumber.pop_back();
            if ( index < _listEnemy.size() )
            {
                _listEnemy[index] = _listEnemy.back();
                _listEnemy.pop_back();
            }
        }
        /** @brief 바디 없는 효과를 하나 세웁니다. 상태가 아니라 복원이 다시 세우지 않는다. */
        void spawnEffect()
        {
            _bEffectPending = SW_TRUE;
            scheduleFlush();
        }

    protected:
        bool startGame() override
        {
            _listEnemyNumber.clear();
            _listEnemyNumber.push_back( 1 );
            _nextEnemyNumber = 2;
            return true;
        }
        void serializeGameState( StateIO& io ) override
        {
            io.header( StateFormatDesc{ "TGME" } );
            io.end();
        }
        void updateGame( GameSeconds frameTime ) override { (void)frameTime; }
        void onFlush( GameObjectManager& manager, bool bRespawnViews ) override
        {
            (void)bRespawnViews; // 걷은 뒤면 `_listEnemy` 가 비어 상태의 적을 모두 세운다
            while ( _listEnemy.size() < _listEnemyNumber.size() )
            {
                const uint32      number = _listEnemyNumber[_listEnemy.size()];
                const float32     height = static_cast<float32>( number );
                GameObject* const pEnemy = spawnPrefab( manager, _enemyPrefab, SpawnedChildKey::make( kEnemySpawnType, number ), "Enemy", _pool );
                SceneComponent*   pRoot  = pEnemy != nullptr ? pEnemy->getPrimarySceneComponent() : nullptr;
                if ( pRoot != nullptr )
                    pRoot->setWorldPosition( float3{ 0.3f * height, 1.0f + 1.2f * height, 0.0f } ); // 서로 부딪히게 쌓는다
                if ( _bDecorateBody == SW_TRUE )
                    GameModeBodyCounterTestComponent::decorate( pEnemy );
                _listEnemy.push_back( pEnemy != nullptr ? pEnemy->getHandle() : GameObjectHandle{} );
                if ( _controllerPrefab.empty() )
                    continue;
                GameObject* const pController = spawnPrefab( manager, _controllerPrefab, SpawnedChildKey::make( kControllerSpawnType, number ), "Controller", _pool );
                _listController.push_back( pController != nullptr ? pController->getHandle() : GameObjectHandle{} );
            }
            if ( _bEffectPending == SW_TRUE )
                (void)spawnPrefab( manager, _effectPrefab, SpawnedChildKey::make( kEffectSpawnType, 0 ), "Effect" );
            _bEffectPending = SW_FALSE;
        }
        void onViewsDespawned() override
        {
            _listEnemy.clear();
            _listController.clear();
        }
    };
} // namespace sw
