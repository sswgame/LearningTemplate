/**
 * @file GameModeEnemyTestComponent.h
 * @brief 디렉터 리플레이 키 테스트(`TestGameModeReplayKey.cpp`)가 다는 디렉터입니다. 상태의 적 수만큼 바디 있는 적을 `spawnPrefab` 으로 세운다(개발 구성만 코드젠).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Foundation/GameObjectHandle.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Runtime/Foundation/GameMode/GameModeComponent.h"

namespace sw
{
    /**
     * @brief 판을 열면 적 하나를 세우고, `addEnemy` 마다 하나씩 더 세우는 디렉터입니다. 적은 상태(`_enemyCount`)에서 다시 세우는 모습이다.
     * @details `spawnEffect` 는 바디 없는 효과를 세운다. 복원은 효과를 다시 세우지 않으므로, 효과가 적 사이에 서도 적의 (디렉터, 차례)가 밀리지 않아야 한다.
     */
    REFLECT( HideInMenu )
    struct GameModeEnemyTestComponent : public GameModeComponent
    {
        REFLECT_BODY();

        GameModeEnemyTestComponent()
            : _enemyCount{ 0 }
            , _enemyPrefab{}
            , _effectPrefab{}
            , _listEnemy{}
            , _pendingEnemyCount{ 0 }
            , _bEffectPending{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        PROPERTY( RuntimeState )
        uint32 _enemyCount;
        PROPERTY()
        string _enemyPrefab; ///< 바디 있는 적 프리팹(씬에 실려 복원한 디렉터도 같은 것을 세운다)
        PROPERTY()
        string                   _effectPrefab; ///< 바디 없는 효과 프리팹
        vector<GameObjectHandle> _listEnemy;    ///< 세운 적(세운 차례)
        uint32                   _pendingEnemyCount;
        uint8                    _bEffectPending : 1;
        [[maybe_unused]] uint8   _reserved       : 7;

        /** @brief 적을 하나 더합니다. 틱 밖이면 그 자리에서 세운다. */
        void addEnemy()
        {
            ++_enemyCount;
            ++_pendingEnemyCount;
            scheduleFlush();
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
            _enemyCount = 1;
            return true;
        }
        void serializeGameState( StateIO& io ) override
        {
            io.header( FormatDesc{ "TGME" } );
            io.end();
        }
        void updateGame( GameSeconds frameTime ) override { (void)frameTime; }
        void onFlush( GameObjectManager& manager, bool bRespawnViews ) override
        {
            const uint32 spawnCount = bRespawnViews ? _enemyCount : _pendingEnemyCount;
            _pendingEnemyCount      = 0;
            for ( uint32 count = 0; count < spawnCount; ++count )
            {
                const float32     index  = static_cast<float32>( _listEnemy.size() );
                GameObject* const pEnemy = spawnPrefab( manager, _enemyPrefab, "Enemy" );
                SceneComponent*   pRoot  = pEnemy != nullptr ? pEnemy->getPrimarySceneComponent() : nullptr;
                if ( pRoot != nullptr )
                    pRoot->setWorldPosition( float3{ 0.3f * index, 1.0f + 1.2f * index, 0.0f } ); // 서로 부딪히게 쌓는다
                _listEnemy.push_back( pEnemy != nullptr ? pEnemy->getHandle() : GameObjectHandle{} );
            }
            if ( _bEffectPending == SW_TRUE )
                (void)spawnPrefab( manager, _effectPrefab, "Effect" );
            _bEffectPending = SW_FALSE;
        }
        void onViewsDespawned() override { _listEnemy.clear(); }
    };
} // namespace sw
