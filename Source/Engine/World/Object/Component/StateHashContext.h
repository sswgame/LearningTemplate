/**
 * @file StateHashContext.h
 * @brief 값 형식의 상태 해시 함수(`ReflectValueOps::_pHashState`)가 받는 문맥입니다.
 */
#pragma once
#include "Foundation/Reflection/ReflectionFwd.h"

namespace sw
{
    class GameObjectManager;

    /** @brief 상태를 접는 컴포넌트의 문맥입니다. 값 형식의 `hashState` 가 `static_cast` 로 되돌려 읽습니다. */
    struct StateHashContext : public StateHashContextBase
    {
        const GameObjectManager* _pManager{ nullptr }; ///< 핸들을 푸는 매니저입니다. 오브젝트에 붙지 않은 컴포넌트면 nullptr 입니다

        explicit StateHashContext( const GameObjectManager* pManager )
            : _pManager{ pManager }
        {
        }
    };
} // namespace sw
