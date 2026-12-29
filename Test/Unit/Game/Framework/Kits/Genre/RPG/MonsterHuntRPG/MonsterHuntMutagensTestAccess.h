/**
 * @file MonsterHuntMutagensTestAccess.h
 * @brief 테스트가 `MonsterHuntMutagens` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntMutagens.h"

#if defined( SW_SHIPPING )
    #error "MonsterHuntMutagensTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MonsterHuntMutagensTestAccess @brief `MonsterHuntMutagens` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MonsterHuntMutagensTestAccess
    {
        static bool isGroupOpen( const MonsterHuntMutagens& self, int32 group ) { return self.isGroupOpen( group ); }
    };
} // namespace sw
