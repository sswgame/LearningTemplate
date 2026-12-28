/**
 * @file GimmickSceneOps.h
 * @brief 내장 노드 종류가 씬에서 하는 일의 함수입니다. 종류 정의(`GimmickNodeRegistry::registerBuiltinTypes`)가 `GimmickSceneBinding` 에 담고, 몸통은 `GimmickComponent.cpp` 에 있습니다.
 * @details 트리거 · 액추에이터를 하나 더하면 종류 정의 한 줄과 그 함수만 더한다. 함수 시그니처는 `GimmickSceneBinding` 의 함수 형식이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class GimmickComponent;
    class GimmickTriggerComponent;
    class SceneComponent;
    struct GimmickRestPose;

    /** @brief 트리거 읽기 한 번이 받는 것입니다. */
    struct GimmickTriggerContext
    {
        const GameObjectManager&       _manager;
        const GameObject&              _target;
        const GimmickTriggerComponent* _pTrigger; ///< `_targetNeed` 가 `Nothing` 인 종류는 찾지 않는다(nullptr)
        int32                          _node;
        bool                           _bFirstStep; ///< 이번 틱의 첫 스텝(충격은 여기서만 읽는다)
    };

    /** @brief 액추에이터 적용 한 번이 받는 것입니다. */
    struct GimmickActuatorContext
    {
        GameObjectManager&     _manager;
        GameObject&            _target;
        SceneComponent*        _pScene;
        const GimmickRestPose& _pose;
        int32                  _node;
        float32                _value; ///< `Gimmick::getActuatorValue`(열림 · 거리 · 높이 · 각도)
    };

    /** @brief 내장 종류의 씬 함수입니다. `GimmickComponent` 의 친구입니다. */
    struct GimmickSceneOps
    {
        // 묶기
        static bool bindProximity( GimmickComponent& self, int32 node, const GameObject* pTarget );
        static bool bindMover( GimmickComponent& self, int32 node, const GameObject* pTarget );
        // 틱 밖에서 받아 두는 값
        static float32 samplePlateWeight( const GimmickTriggerComponent& trigger );
        // 트리거 읽기
        static void readVolume( GimmickComponent& self, const GimmickTriggerContext& context );
        static void readPressurePlate( GimmickComponent& self, const GimmickTriggerContext& context );
        static void readDamage( GimmickComponent& self, const GimmickTriggerContext& context );
        static void readInteraction( GimmickComponent& self, const GimmickTriggerContext& context );
        static void readSignal( GimmickComponent& self, const GimmickTriggerContext& context );
        static void readLaser( GimmickComponent& self, const GimmickTriggerContext& context );
        static void readProximity( GimmickComponent& self, const GimmickTriggerContext& context );
        static void readSpawner( GimmickComponent& self, const GimmickTriggerContext& context );
        // 액추에이터 적용
        static void applyDoor( GimmickComponent& self, const GimmickActuatorContext& context );
        static void applyElevator( GimmickComponent& self, const GimmickActuatorContext& context );
        static void applyRotator( GimmickComponent& self, const GimmickActuatorContext& context );
        static void applyMover( GimmickComponent& self, const GimmickActuatorContext& context );
        static void applyHazard( GimmickComponent& self, const GimmickActuatorContext& context );
        static void applyLight( GimmickComponent& self, const GimmickActuatorContext& context );
        static void applyEnable( GimmickComponent& self, const GimmickActuatorContext& context );
        static void applySpawner( GimmickComponent& self, const GimmickActuatorContext& context );
        static void applySound( GimmickComponent& self, const GimmickActuatorContext& context );
    };
} // namespace sw
