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
     * @brief 찍을 때 오브젝트 id → 지금 id 입니다. 언리얼이 저장한 오브젝트 참조를 읽을 때 경로로 다시 푸는 자리입니다.
     * @details 바이트를 읽는 `Archive` 가 빌려 든다(`Archive::setObjectIDRemap`).
     */
    struct ObjectIDRemap
    {
        unordered_map<uint64, uint64> _mapObjectID{};
        bool                          _bDropUnmapped{ false }; ///< 다른 실행의 세이브다. 표에 없는 id 는 남의 오브젝트일 수 있어 0 으로 버린다

        uint64 translate( uint64 savedID ) const
        {
            const auto found = _mapObjectID.find( savedID );
            if ( found != _mapObjectID.end() )
                return found->second;
            return _bDropUnmapped ? 0 : savedID;
        }
    };
} // namespace sw
