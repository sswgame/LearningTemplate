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
     * @brief 다른 실행에서 찍을 때의 오브젝트 id → 지금 id 입니다. 언리얼이 저장한 오브젝트 참조를 읽을 때 경로로 다시 푸는 자리입니다.
     * @details 바이트를 읽는 `Archive` 가 빌려 든다(`Archive::setObjectIDRemap`). 같은 실행은 id 를 되살리므로 표를 두지 않는다.
     */
    struct ObjectIDRemap
    {
        unordered_map<uint64, uint64> _mapObjectID{};

        /** @brief 표에 없는 id 는 남의 오브젝트일 수 있어 0 입니다. */
        uint64 translate( uint64 savedID ) const
        {
            const auto found = _mapObjectID.find( savedID );
            return found != _mapObjectID.end() ? found->second : uint64{ 0 };
        }
    };
} // namespace sw
