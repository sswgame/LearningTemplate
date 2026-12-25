#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"

#include "Engine/World/Environment/Foliage/FoliageComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 식생의 벤 자리를 모든 게임의 상태 스냅샷(세이브 · 핫 리로드, 스트리밍 셀에 든 식생은 셀의 떠 둔 상태)에 싣습니다. 식생은 엔진 형식이라 GF 에 주인 파일이 없어 등록을 여기 둔다. */
        const StatefulComponentAutoRegister<FoliageComponent> s_foliageStateRegistration{ "FoliageComponent" };
    } // namespace
} // namespace sw
