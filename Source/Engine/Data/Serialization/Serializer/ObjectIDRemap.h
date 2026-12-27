/**
 * @file ObjectIDRemap.h
 * @brief 상태 바이트에 값 그대로 실린 오브젝트 id 를 복원 때 지금 id 로 옮기는 표입니다(`StateIO::objectID`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"

namespace sw
{
    /**
     * @struct ObjectIDRemap
     * @brief 찍을 때의 오브젝트 id → 지금 id 입니다. 언리얼이 저장한 오브젝트 참조를 읽을 때 경로로 다시 푸는 자리입니다.
     * @details 바이트를 읽는 `Archive` 가 빌려 든다(`Archive::setObjectIDRemap`). 세이브 봉투의 씬 섹션은 다른 실행에서만, 셀 · 레이어 · 하위 레벨 씬 오브젝트는
     *          다시 지어 id 가 바뀌면 같은 실행에서도 표를 둔다(`Scene::restoreComponentStates`).
     */
    struct ObjectIDRemap
    {
        unordered_map<uint64, uint64> _objectIDMap{};
        bool                          _bKeepUnlisted{ false }; ///< 같은 실행에서 찍은 바이트다. 표에 없는 id 를 그대로 둔다

        /** @brief 표에 없는 id 는 같은 실행의 바이트면 그대로이고, 아니면 남의 오브젝트일 수 있어 0 입니다. */
        uint64 translate( uint64 savedID ) const
        {
            const auto found = _objectIDMap.find( savedID );
            if ( found != _objectIDMap.end() )
                return found->second;
            return _bKeepUnlisted ? savedID : uint64{ 0 };
        }
    };
} // namespace sw
