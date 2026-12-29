/**
 * @file FixedStepTickListTestAccess.h
 * @brief 테스트가 고정 스텝 목록(`FixedStepTickList`)의 구성원 수를 읽는 곳입니다. 테스트(`Test/`)만 include 한다.
 * @details 운영 코드는 구성원 수를 묻지 않아 공개 API 에 없다(`FixedStepTickList.h`).
 */
#pragma once
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepTickList.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "FixedStepTickListTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct FixedStepTickListTestAccess @brief 고정 스텝 목록의 칸을 `PROPERTY( NoSave )` 개발 구성 칸으로 읽습니다. */
    struct FixedStepTickListTestAccess
    {
        static constexpr const utf8* kArrListMemberField = "_arrListMember";

        static constexpr const utf8* kLocationMapField = "_mapLocation";

        /** @brief 구성원 수입니다(꺼진 것 포함). */
        static uint32 getMemberCount( const FixedStepTickList& list )
        {
            return static_cast<uint32>( test::ReflectedFieldRead::readReference<unordered_map<const Component*, FixedStepTickList::Location>>( list, kLocationMapField ).size() );
        }
        static bool isRegistered( const FixedStepTickList& self, const Component& component, FixedStepGroup group )
        {
            const auto found = test::ReflectedFieldRead::readReference<unordered_map<const Component*, FixedStepTickList::Location>>( self, kLocationMapField ).find( &component );
            return found != test::ReflectedFieldRead::readReference<unordered_map<const Component*, FixedStepTickList::Location>>( self, kLocationMapField ).end() && test::ReflectedFieldRead::readReference<array<vector<FixedStepTickList::Member>, FixedStepTickList::kPhaseBucketCount>>( self, kArrListMemberField )[found->second._bucket][found->second._index]._arrFunction[group] != nullptr;
        }
    };
} // namespace sw
