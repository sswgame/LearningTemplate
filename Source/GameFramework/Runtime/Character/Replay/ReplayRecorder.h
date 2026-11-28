/**
 * @file ReplayRecorder.h
 * @brief 리플레이 기록기입니다. 틱마다 의도 · 프레임 dt · 씨앗 · 비동기 도착 · 복원 표시 · 키 스냅샷 · 상태 해시를 `.swreplay`(`ReplayFile`) 덩이로 더합니다.
 * @details 덩이 바이트(틱은 덩이 머리에 있다):
 *          | 트랙 | 바이트 |
 *          | --- | --- |
 *          | `Intent` | 비트 스트림: 새 폰 수(가변 정수) · 새 폰 이름(blob), 의도 수(가변 정수) · 의도마다 폰 번호(가변 정수) + `ControlIntent::write` |
 *          | `FrameDelta` | dt 초 f32 |
 *          | `Seed` | 씨앗 u64 |
 *          | `Arrival` | 도착한 것의 id u64(스트리밍 셀 · 로드한 에셋) |
 *          | `Restore` | 되돌아간 키 틱 u32 |
 *          | `KeySnapshot` | 키 상태 바이트 그대로 |
 *          | `StateHash` | 상태 해시 u64 |
 *          폰 번호는 그 파일에서 폰이 처음 보인 차례(`ControlIntentHistory` 의 트랙 번호)이고, 이름은 처음 보인 틱의 덩이에만 싣는다.
 *          읽기는 `ControlIntentHistory::readChunks` 다. 언리얼 `UDemoNetDriver` 가 틱마다 패킷 덩이를 스트리머에 넘기는 자리이고, 패킷 대신 의도를 싣는다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Replay/ReplayFile.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    class ControlIntentHistory;

    /**
     * @class ReplayRecorder
     * @brief 파일 하나에 덩이를 더하는 기록기입니다. 의도는 기록 하나(`ControlIntentHistory`)에서만 받습니다(폰 번호가 그 기록의 트랙 번호라서). 게임 스레드에서 씁니다.
     */
    class SW_GF_API ReplayRecorder
    {
    public:
        /** @brief @p buildID(보통 `ModuleRegistrationHostSubsystem::findThisBuildID`)를 찍을 빈 기록입니다. */
        explicit ReplayRecorder( uint64 buildID );

        /**
         * @brief @p history 에서 @p tick 의 의도를 트랙마다 찾아(`findIntent`) `Intent` 덩이 하나로 더합니다. 처음 보는 트랙의 이름도 함께 싣습니다.
         * @return 의도 하나라도 쓰지 못하면(`ControlIntent::write`) 덩이를 더하지 않고 false 입니다. 그 틱에 의도도 새 폰도 없으면 덩이 없이 true 입니다.
         */
        [[nodiscard]] bool recordIntents( uint32 tick, const ControlIntentHistory& history );
        /**
         * @brief @p history 고리에 남은 모든 틱을 이른 것부터 `recordIntents` 합니다(`intent.save` 가 켜 두었던 기록을 한 번에 싣는다).
         * @details 고리가 돌아 앞을 잊은 트랙은 남은 틱부터 실리고 경고한다. 그 파일은 씬 처음부터 재생하면 맞지 않는다.
         */
        [[nodiscard]] bool recordHistory( const ControlIntentHistory& history );
        void               recordFrameDelta( uint32 tick, float32 deltaSeconds );
        void               recordSeed( uint32 tick, uint64 seed );
        void               recordArrival( uint32 tick, uint64 arrivalID );
        void               recordRestore( uint32 tick, uint32 keyTick );
        void               recordKeySnapshot( uint32 tick, vector<uint8> stateBytes );
        void               recordStateHash( uint32 tick, uint64 stateHash );

        /** @brief 지금까지의 덩이를 @p absPath 에 씁니다. 쓰지 못하면 false 입니다. */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath ) const;

        const ReplayFile& getFile() const { return _file; }

    private:
        ReplayFile _file;
        int32      _namedTrackCount; ///< 이름을 이미 실은 트랙 수(그 뒤 트랙은 다음 `Intent` 덩이가 이름을 싣는다)
    };
} // namespace sw
