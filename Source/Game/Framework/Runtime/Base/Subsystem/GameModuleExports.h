/**
 * @file GameModuleExports.h
 * @brief 게임 모듈의 진입점(C-ABI) 구현을 위한 매크로 모음입니다.
 *
 * @note 경계 계약(`Engine/Base/Module/GameAPI.h`)을 채우는 모듈 쪽 접착제입니다. 서비스 연결 함수(`linkGameSubsystems`)는 GameFramework 가
 *       정의합니다(`GameSubsystems.h`). 모듈 구현 `.cpp` 만 include 합니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/Module/GameAPI.h"
#include "Engine/Base/Module/ModuleABIMacros.h"
#include "Engine/Base/Module/ModuleForwardUtil.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    // 아래 매크로가 불투명 창 핸들을 되돌릴 때만 필요하다. 계약 헤더(`GameAPI.h`)는 이 형식을 모른다.
    class GenericWindow;

    /** @brief 게임 모듈의 표 항목이 부르는 전달 도우미입니다 — 모듈 코드를 부르는 동안의 할당을 `kGameModuleMemoryTag` 로 센다. */
    using GameModuleForwardUtil = ModuleForwardUtil<kGameModuleMemoryTag>;
} // namespace sw

/**
 * @brief 게임 모듈의 C-ABI 함수 테이블을 한 줄로 구현하고 export 하는 매크로입니다.
 * @param GameClass sw::IGame 인터페이스를 구현하는 게임 클래스
 * @details 핸들 캐스팅과 널 검사는 `ModuleForwardUtil` 이 합니다. 테이블에 항목을 하나 더
 *          붙일 때 건드릴 곳은 `GameAPI` 구조체 한 줄과 여기 한 줄이어야 합니다.
 */
// 이 매크로 인자는 타입 이름이다. 괄호로 감싸면 `sw::make_unique<(GameClass)>()` 처럼 되어
// 문법이 깨진다. 검사기는 인자를 식으로 가정한다. 매크로 본문은 줄 연결이라 중간에
// 주석을 넣을 수 없으므로 정의 전체를 범위로 덮는다.
// NOLINTBEGIN(bugprone-macro-parentheses)
#define SW_IMPLEMENT_GAME_MODULE( GameClass )                                                                                                                                                                             \
    extern "C" SW_MODULE_API bool exportGameAPI( sw::GameAPI* pOutAPI )                                                                                                                                                   \
    {                                                                                                                                                                                                                     \
        if ( pOutAPI == nullptr )                                                                                                                                                                                         \
            return false;                                                                                                                                                                                                 \
        pOutAPI->create     = []() -> sw::GameHandle { return sw::GameModuleForwardUtil::create<GameClass>(); };                                                                                                          \
        pOutAPI->destroy    = []( sw::GameHandle gameHandle ) { sw::GameModuleForwardUtil::destroy<GameClass>( gameHandle ); };                                                                                           \
        pOutAPI->initialize = []( sw::GameHandle gameHandle, sw::WindowHandle windowHandle ) -> bool                                                                                                                      \
        { return sw::GameModuleForwardUtil::callOr<GameClass, bool>( gameHandle, false, &GameClass::initialize, static_cast<sw::GenericWindow*>( windowHandle ) ); };                                                     \
        pOutAPI->shutdown        = []( sw::GameHandle gameHandle ) { sw::GameModuleForwardUtil::callVoid<GameClass>( gameHandle, &GameClass::shutdown ); };                                                               \
        pOutAPI->update          = []( sw::GameHandle gameHandle, float32 deltaTime ) { sw::GameModuleForwardUtil::callVoid<GameClass>( gameHandle, &GameClass::update, sw::GameSeconds{ deltaTime } ); };                \
        pOutAPI->fixedUpdate     = []( sw::GameHandle gameHandle, float32 fixedDeltaTime ) { sw::GameModuleForwardUtil::callVoid<GameClass>( gameHandle, &GameClass::fixedUpdate, sw::StepSeconds{ fixedDeltaTime } ); }; \
        pOutAPI->registerService = []( const sw::ISubsystemLocator* pService )                                                                                                                                            \
        {                                                                                                                                                                                                                 \
            if ( pService != nullptr )                                                                                                                                                                                    \
                sw::game::linkGameSubsystems( *pService );                                                                                                                                                                \
            else                                                                                                                                                                                                          \
                sw::game::unlinkGameSubsystems();                                                                                                                                                                         \
        };                                                                                                                                                                                                                \
        pOutAPI->serializeState = []( sw::GameHandle gameHandle, const sw::StateBufferSink* pSink ) -> bool                                                                                                               \
        {                                                                                                                                                                                                                 \
            const bool bHasSink = pSink != nullptr && pSink->allocate != nullptr;                                                                                                                                         \
            if ( bHasSink == false )                                                                                                                                                                                      \
                return false;                                                                                                                                                                                             \
            sw::vector<uint8> bytes;                                                                                                                                                                                      \
            if ( sw::GameModuleForwardUtil::callOr<GameClass, bool>( gameHandle, false, &GameClass::serializeState, bytes ) == false )                                                                                    \
                return false;                                                                                                                                                                                             \
            if ( bytes.empty() )                                                                                                                                                                                          \
                return true;                                                                                                                                                                                              \
            void* pBuffer = pSink->allocate( pSink->_pContext, static_cast<uint32>( bytes.size() ) );                                                                                                                     \
            if ( pBuffer == nullptr )                                                                                                                                                                                     \
                return false;                                                                                                                                                                                             \
            sw::Memory::copy( pBuffer, bytes.data(), bytes.size() );                                                                                                                                                      \
            return true;                                                                                                                                                                                                  \
        };                                                                                                                                                                                                                \
        pOutAPI->deserializeState = []( sw::GameHandle gameHandle, const void* pInBuffer, uint32 bufferSize ) -> bool                                                                                                     \
        { return sw::GameModuleForwardUtil::callOr<GameClass, bool>( gameHandle, false, &GameClass::deserializeState, pInBuffer, bufferSize ); };                                                                         \
        return true;                                                                                                                                                                                                      \
    }
// NOLINTEND(bugprone-macro-parentheses)
