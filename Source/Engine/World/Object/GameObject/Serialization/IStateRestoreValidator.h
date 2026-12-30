/**
 * @file IStateRestoreValidator.h
 * @brief 복원한 상태가 다시 세우기 · 시작 뒤에도 그대로인지 보는 개발 구현의 인터페이스입니다. 어긋나면 키 복원 · 리플레이 재생이 기록과 갈립니다.
 * @details 거는 대상은 `EngineDevTable::_stateRestore` 이고 구현은 `Dev/Engine/World/Object/GameObject/Serialization/StateRestoreValidator.cpp` 다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    class Component;
    class GameObject;

    /**
     * @class IStateRestoreValidator
     * @brief 상태 바이트를 견주기만 합니다. 상태를 고치지 않습니다.
     */
    class IStateRestoreValidator
    {
    public:
        virtual ~IStateRestoreValidator() = default;

        /** @brief @p component 가 읽은 상태로 다시 세우기(`GameModeComponent::onStateRestored`)를 부르기 직전입니다. @p stateBytes 는 지금 상태를 쓴 바이트입니다. */
        virtual void onRestoreNotifyStarted( const Component& component, vector<uint8> stateBytes ) = 0;
        /** @brief 다시 세우기가 끝났습니다. 짝이 되는 시작을 받지 못했으면 견주지 않습니다. */
        virtual void onRestoreNotifyFinished( const Component& component, const vector<uint8>& stateBytes ) = 0;
        /** @brief 되살린 파생 몸 @p object 가 시작한 뒤 읽은 상태 @p savedBytes 를 다시 입혔습니다. 바이트에 실린 오브젝트 id 를 옮긴 복원은 견줄 수 없어 알리지 않습니다. */
        virtual void onDerivedStateRestored( const GameObject& object, const vector<uint8>& savedBytes ) = 0;
    };
} // namespace sw
