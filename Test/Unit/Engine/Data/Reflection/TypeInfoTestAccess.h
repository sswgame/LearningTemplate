#pragma once
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    /** @brief `TypeInfo` 의 파생 캐시 상태를 읽는 테스트 창구입니다. 칸이 공개라 `friend` 는 필요 없다(운영 코드가 부르지 않아 접근자를 지웠다). */
    struct TypeInfoTestAccess
    {
        /** @brief 조상 테이블이 만들어져 있으면 true 입니다. */
        static bool hasAncestorDisplay( const TypeInfo& type )
        {
            return type._castHeader._ancestorDepth.load( std::memory_order_acquire ) < constant::reflection::kAncestorDisplayDepth;
        }
        /** @brief 자기 이름 색인이 지어져 있으면 true 입니다(선형으로 찾는 작은 목록은 지을 것이 없어 true). */
        static bool isLookupCacheBuilt( const TypeInfo& type ) { return type._derived._ownNameIndex.isBuilt( type ); }
        /** @brief 직렬화나 복사에서 memcpy POD 경로를 쓸 수 있다는 판정이 켜져 있으면 true 입니다(판정을 구한 타입만). */
        static bool usesPODCopyFastPath( const TypeInfo& type )
        {
            return EnumUtil::hasAnyFlag( type._derived._derivedFlags.load(), TypeDerivedFlag::PODFastPath );
        }
    };
} // namespace sw
