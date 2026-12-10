/**
 * @file Engine/CoreSubsystems/EngineCoreSubsystemSlots.cpp
 * @brief Core 층 형식의 서브시스템(이벤트 · 압축 코덱 · 태스크 · 비동기 파일 IO) 등록입니다.
 * @details Core 는 엔진의 등록 틀(`EngineSubsystemRegistration.h`)을 볼 수 없으므로(층이 아래다) 그 형식의 등록은 Core 서비스의 서브시스템 곁(`Engine/CoreSubsystems`)인 이 파일에 둔다.
 *          서브시스템 칸 선언(`SW_SUBSYSTEM_SLOT`)은 Core 헤더에 있고 칸 정의 · 등록이 여기 있다. 다른 서브시스템은 제 .cpp 에 등록한다.
 */
#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Compression/CompressionCodecInfo.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/File/AsyncFileIOSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 엔진 코덱(LZ4 · Zstd · Zlib)의 등록 구독을 듭니다. 레지스트리 바로 뒤에 서서 먼저 내려간다. */
        class EngineCompressionCodecsSubsystem final : public Subsystem
        {
        public:
            static constexpr MemoryTag   kSubsystemMemoryTag = MemoryTag::EngineMisc; ///< 할당 용도(`Subsystem::getSubsystemMemoryTag`)
            static constexpr const utf8* kSubsystemName      = "EngineCompressionCodecsSubsystem";

            explicit EngineCompressionCodecsSubsystem( CompressionCodecRegistrySubsystem& registry )
                : _listSubscription{ CompressionCodecInfo::registerAll( registry ) }
            {
            }

            SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
            void                shutdownSubsystem() override {}
            const utf8*         getSubsystemName() const override { return kSubsystemName; }

        private:
            vector<Subscription> _listSubscription;
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( EventDispatcherSubsystem, GameVisible, GameInstance, Shared, (), SW_ENGINE_DEFAULT_FACTORY( EventDispatcherSubsystem ) );

    SW_ENGINE_SUBSYSTEM_WITH_SLOT( CompressionCodecRegistrySubsystem, GameVisible, Process, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        (void)scope.emplaceSubsystem<EngineCompressionCodecsSubsystem>( scope.emplaceSubsystem<CompressionCodecRegistrySubsystem>() );
    } );

    // 워커 수는 명령줄 `-workers=N` 이 정한다(없으면 코어 수). 명령줄은 코어 범위에 있어 상위 범위로 올라가며 찾는다 — 공장 범위의 먼저 만들 타입이 아니다.
    // 게임 모듈에도 보인다 — 키트(계정 서버의 비밀번호 해시 줄 · RTS 길찾기)가 작업 풀을 쓴다(언리얼 게임 모듈도 태스크 그래프를 그대로 쓴다).
    // 범위 밖의 값은 명령줄 `parse` 가 범위 표로 거절한다. 표의 범위가 워커 칸 수와 어긋나지 않게 여기서 맞춘다.
    static_assert( CommandLine::getArgumentRange( CommandLineArgument::WORKERS )._minValue == 1 &&
                       CommandLine::getArgumentRange( CommandLineArgument::WORKERS )._maxValue == static_cast<int32>( TaskSubsystem::kMaxWorkerCount ),
                   "ArgumentList.xxx WORKERS range must be 1 to TaskSubsystem::kMaxWorkerCount" );
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( TaskSubsystem, GameVisible, Process, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        TaskSubsystem&     taskManager = scope.emplaceSubsystem<TaskSubsystem>();
        const CommandLine& commandLine = getSubsystemFrom<CommandLine>( scope.getScope() );
        uint32             workerCount = 0;
        if ( commandLine.getArgument( CommandLineArgument::WORKERS, workerCount ) )
            taskManager.setSubsystemWorkerCount( workerCount );
    } );

    // 완료 콜백(팩 해제 · CRC · 스트리밍 완료 기록)은 태스크 워커에서 돈다 — IO 스레드는 다음 읽기를 거는 일만 한다. 공장이 태스크 매니저를 찾으므로 그것을 먼저 만든다.
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( AsyncFileIOSubsystem, HostOnly, Process, Startup, ( TaskSubsystem ), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        AsyncFileIODesc fileIOSettings{};
        fileIOSettings._pTaskManager = &scope.get<TaskSubsystem>();
        scope.emplaceSubsystem<AsyncFileIOSubsystem>().setSubsystemSettings( fileIOSettings );
    } );
} // namespace sw
