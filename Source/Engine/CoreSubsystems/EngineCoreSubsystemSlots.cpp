/**
 * @file Engine/CoreSubsystems/EngineCoreSubsystemSlots.cpp
 * @brief Core 층 형식의 서브시스템(이벤트 · 압축 코덱 · 태스크 · 비동기 파일 IO) 등록입니다.
 * @details Core 는 엔진의 등록 틀(`EngineSubsystemRegistration.h`)을 볼 수 없으므로(층이 아래다) 그 형식의 등록은 Core 서비스의 서브시스템 곁(`Engine/CoreSubsystems`)인 이 파일에 둔다.
 *          서브시스템 칸 선언(`SW_SUBSYSTEM_SLOT`)은 Core 헤더에 있고 칸 정의 · 등록이 여기 있다. 다른 서브시스템은 제 .cpp 에 등록한다.
 */
#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Subsystem/DelegateSubsystem.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Compression/CompressionCodecInfo.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/File/AsyncFileIOSubsystem.h"

namespace sw
{
    SW_ENGINE_SUBSYSTEM_SLOT( EventDispatcherSubsystem );
    SW_ENGINE_SUBSYSTEM( EventDispatcherSubsystem, Shared, engine::kDefaultSubsystemFactory );

    // 엔진 코덱(LZ4 · Zstd · Zlib)은 레지스트리를 만들 때 등록하고, 레지스트리보다 먼저 내려가는 짝이 등록 구독을 놓는다. 구독은 이동 전용이고 델리게이트는
    // 람다를 복사하므로 공유 포인터로 든다 — 짝이 사라질 때(정지를 부르지 못한 기동 실패 포함) 함께 풀린다.
    SW_ENGINE_SUBSYSTEM_SLOT( CompressionCodecRegistrySubsystem );
    SW_ENGINE_SUBSYSTEM( CompressionCodecRegistrySubsystem, Startup, []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        CompressionCodecRegistrySubsystem&     registry         = scope.emplaceSubsystem<CompressionCodecRegistrySubsystem>();
        const shared_ptr<vector<Subscription>> pSubscription    = make_shared<vector<Subscription>>( CompressionCodecInfo::registerAll( registry ) );
        static constexpr const utf8*           kArrDependency[] = { CompressionCodecRegistrySubsystem::kSubsystemName };
        (void)scope.getScope().add( make_unique<DelegateSubsystem>( "CompressionCodecs", kArrDependency, nullptr, SW_DELEGATE_LAMBDA( DelegateSubsystem::StopDelegate, [pSubscription]()
        { pSubscription->clear(); } ) ) );
    } );

    // 워커 수는 명령줄 `-workers=N` 이 정한다(없으면 코어 수). 명령줄은 등록 없이 코어 범위에 있어 받아도 의존을 적지 않는다(범위 수명이 보장한다).
    // 게임 모듈에도 보인다 — 키트(계정 서버의 비밀번호 해시 줄 · RTS 길찾기)가 작업 풀을 쓴다(언리얼 게임 모듈도 태스크 그래프를 그대로 쓴다).
    // 범위 밖의 값은 명령줄 `parse` 가 범위 표로 거절한다. 표의 범위가 워커 칸 수와 어긋나지 않게 여기서 맞춘다.
    static_assert( CommandLine::getArgumentRange( CommandLineArgument::WORKERS )._minValue == 1 &&
                       CommandLine::getArgumentRange( CommandLineArgument::WORKERS )._maxValue == static_cast<int32>( TaskSubsystem::kMaxWorkerCount ),
                   "ArgumentList.xxx WORKERS range must be 1 to TaskSubsystem::kMaxWorkerCount" );
    SW_ENGINE_SUBSYSTEM_SLOT( TaskSubsystem );
    SW_ENGINE_SUBSYSTEM( TaskSubsystem, Startup, []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        TaskSubsystem&     taskManager = scope.emplaceSubsystem<TaskSubsystem>();
        const CommandLine& commandLine = scope.get<CommandLine>();
        uint32             workerCount = 0;
        if ( commandLine.getArgument( CommandLineArgument::WORKERS, workerCount ) )
            taskManager.setSubsystemWorkerCount( workerCount );
    } );

    // 완료 콜백(팩 해제 · CRC · 스트리밍 완료 기록)은 태스크 워커에서 돈다 — IO 스레드는 다음 읽기를 거는 일만 한다. 공장이 태스크 매니저를 받으므로 그 공장이 먼저 돌고 의존이 적힌다.
    SW_ENGINE_SUBSYSTEM_SLOT( AsyncFileIOSubsystem );
    SW_ENGINE_SUBSYSTEM( AsyncFileIOSubsystem, Startup, []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        AsyncFileIODesc fileIOSettings{};
        fileIOSettings._pTaskManager = &scope.get<TaskSubsystem>();
        scope.emplaceSubsystem<AsyncFileIOSubsystem>().setSubsystemSettings( fileIOSettings );
    } );
} // namespace sw
