/**
 * @file GameInstanceTestAccess.h
 * @brief 테스트가 `GameInstance` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Base/Save/IGameStateHost.h"
#include "Game/Framework/Runtime/Instance/GameInstance.h"

#if defined( SW_SHIPPING )
    #error "GameInstanceTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GameInstanceTestAccess @brief `GameInstance` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameInstanceTestAccess
    {
        static IGameStateHost& getStateHost( GameInstance& self ) { return self.getStateHost(); }
        static bool            captureSnapshot( GameInstance& self, SerializePurpose purpose, vector<uint8>& outBytes ) { return self.captureSnapshot( purpose, outBytes ); }
        static bool            restoreSnapshot( GameInstance& self, SerializePurpose purpose, const vector<uint8>& inBytes, unordered_map<uint64, uint64>* pOutMapObjectID = nullptr ) { return self.restoreSnapshot( purpose, inBytes, pOutMapObjectID ); }
        static SaveBlockList&  getSaveBlockList( GameInstance& self ) { return self.getSaveBlockList(); }
    };
} // namespace sw
