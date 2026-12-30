/**
 * @file FrameSystemUser.h
 * @brief 프레임 시스템을 쓰는 컴포넌트의 등록 · 해제가 사용자 수를 맞게 세는지 보는 확인입니다. Runtime 과 키트의 테스트가 제 컴포넌트로 부른다(nogpu).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/ISceneFrameSystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @brief 컴포넌트 형식과 그것이 쥐는 프레임 시스템의 키(`kFrameSystemKey`)입니다. 시스템 형식이 .cpp 안에 있는 것이 많아 이름으로 찾는다. */
    struct FrameSystemUser
    {
        const utf8* _pComponentType{ nullptr };
        const utf8* _pSystemKey{ nullptr };

        /** @brief 키로 붙은 프레임 시스템이 있는지 봅니다(`GameObjectManager` 의 비공개 찾기). */
        static bool hasFrameSystem( const GameObjectManager& manager, const utf8* pKey )
        {
            return test::ReflectedMethod<ISceneFrameSystem*( const hashed_string& )>::call( manager, "findFrameSystemByKey", hashed_string( pKey ) ) != nullptr;
        }

        static void destroyNow( GameObjectManager& manager, GameObject* pObject )
        {
            manager.destroyGameObject( pObject );
            manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
        }

        /**
         * @brief 같은 컴포넌트 둘 가운데 하나를 떼면 시스템이 남고, 마지막을 떼면 떨어지는지 단언합니다.
         * @details 변이: 등록에서 올리지 않으면(`getOrCreateFrameSystem`) 해제의 단언이 지고, 해제에서 내리지 않으면 끝까지 붙어 있다.
         */
        void expectDetachesWithLastComponent() const
        {
            GameObjectManager manager;
            SW_EXPECT_FALSE( hasFrameSystem( manager, _pSystemKey ) );
            GameObject* pFirst  = manager.createGameObject( hashed_string( "First" ) );
            GameObject* pSecond = manager.createGameObject( hashed_string( "Second" ) );
            SW_REQUIRE_NOT_NULL( manager.addComponentByName( pFirst, hashed_string( _pComponentType ) ) );
            SW_REQUIRE_NOT_NULL( manager.addComponentByName( pSecond, hashed_string( _pComponentType ) ) );
            SW_EXPECT_TRUE( hasFrameSystem( manager, _pSystemKey ) );
            destroyNow( manager, pFirst );
            SW_EXPECT_TRUE( hasFrameSystem( manager, _pSystemKey ) );
            destroyNow( manager, pSecond );
            SW_EXPECT_FALSE( hasFrameSystem( manager, _pSystemKey ) );
        }
    };
} // namespace sw
