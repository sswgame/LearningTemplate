/**
 * @file Core/Subsystem/SubsystemSimulationState.h
 * @brief 서브시스템이 리플레이 · 되감기 키에 싣는 시뮬레이션 상태의 선언입니다. 씬 · 엔진 · 게임 인스턴스 서브시스템이 함께 쓴다.
 * @details 덩이를 쓰고 읽는 코덱은 로그를 남기므로 Log 위의 `SubsystemSimulationChunks`(Engine)에 있다(Core/Subsystem 은 Log 아래 층).
 *          키 = 씬 스냅숏 + 서브시스템마다 이름 · 판 번호를 붙인 덩이. 씬 스냅숏은 오브젝트 · 컴포넌트만 싣고,
 *          서브시스템이 따로 든 상태 가운데 다음 틱을 바꾸는 것(물리 접촉 캐시 · 내비 군중 통로 · 애니메이션 갱신 프레임)은 서브시스템이 직접 싣는다.
 *          등록하는 자리(씬은 `SW_SCENE_SUBSYSTEM`)가 셋 중 하나를 꼭 고르고
 *          `carried` 와 재정의가 맞는지 형식으로 본다. 기본값이 없어 새 서브시스템이 정하지 않고 지나가지 못한다.
 *          Unity Netcode 는 스냅숏에 들 상태를 `[GhostField]` 로 선언받고, 언리얼 리플레이 체크포인트는 월드 서브시스템 상태를 손으로 붙여 빠뜨림을 막지 못한다. 앞쪽을 따랐다.
 */
#pragma once
#include "Core/Container/unordered_map.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Subsystem/Subsystem.h"

#include <type_traits>

namespace sw
{
    /** @struct SubsystemSimulationRestoreContext @brief 키 복원이 서브시스템에 넘기는 문맥입니다. `Subsystem.h` 가 해시 맵을 포함하지 않고 앞 선언으로 받게 묶었다. */
    struct SubsystemSimulationRestoreContext
    {
        const unordered_map<uint64, uint64>& _mapObjectID; ///< 키를 찍을 때의 오브젝트 id → 지금 id(씬 스냅숏 복원이 낸 표). 다른 실행에서 되돌리면 id 가 새로 매겨진다
    };

    /** @brief 서브시스템이 키에 상태를 싣는지와 그 까닭입니다. */
    enum class SubsystemSimulationStateKind : uint8
    {
        Carried,      ///< 다음 틱을 바꾸는 상태를 들고 있어 키에 싣는다(`writeSimulationState` · `restoreSimulationState` 를 재정의한다)
        Derived,      ///< 오브젝트 · 컴포넌트 · 설정에서 다시 짓는 파생(등록 목록 · 색인 · 캐시)이라 스냅숏 복원으로 같아진다
        Presentation, ///< 그리기 · 소리 · 화면 · 진단 · 플랫폼 전용이라 다음 틱의 시뮬레이션 상태에 닿지 않는다
    };

    /** @class SubsystemSimulationState @brief 등록하는 자리의 선언입니다. `carried( 판 )` · `derived()` · `presentation()` 으로 만든다. */
    class SubsystemSimulationState
    {
    public:
        static constexpr SubsystemSimulationState carried( uint32 version ) { return SubsystemSimulationState{ SubsystemSimulationStateKind::Carried, version }; }
        static constexpr SubsystemSimulationState derived() { return SubsystemSimulationState{ SubsystemSimulationStateKind::Derived, 0 }; }
        static constexpr SubsystemSimulationState presentation() { return SubsystemSimulationState{ SubsystemSimulationStateKind::Presentation, 0 }; }

        constexpr SubsystemSimulationStateKind getKind() const { return _kind; }
        constexpr bool                         isCarried() const { return _kind == SubsystemSimulationStateKind::Carried; }
        /** @brief 덩이 판 번호입니다(`Carried` 만). 바이트 모양을 바꾸면 올린다. 다른 판의 키는 복원이 거절한다. */
        constexpr uint32 getVersion() const { return _version; }

        /**
         * @brief @p TService 가 시뮬레이션 상태의 쓰기 · 복원을 직접 재정의했는지입니다. 둘 중 하나만 재정의했으면 컴파일 오류이고, 서브시스템이 아닌 형식은 false 다.
         * @details 재정의하지 않았으면 `&TService::writeSimulationState` 의 형식이 `Subsystem` 의 멤버 포인터 그대로다(`kGameInstanceStateOverrideCount` 와 같은 방법).
         */
        template <typename TService>
        static constexpr bool isDeclaredBy()
        {
            if constexpr ( std::is_base_of_v<Subsystem, TService> )
            {
                constexpr bool bWrite   = std::is_same_v<decltype( &TService::writeSimulationState ), decltype( &Subsystem::writeSimulationState )> == false;
                constexpr bool bRestore = std::is_same_v<decltype( &TService::restoreSimulationState ), decltype( &Subsystem::restoreSimulationState )> == false;
                static_assert( bWrite == bRestore, "A subsystem that writes a simulation state must also restore it (and the other way round)" );
                return bWrite;
            }
            else
            {
                return false;
            }
        }

        /** @brief 선언이 @p TService 의 재정의와 맞으면 true 입니다(`carried` 면 재정의가 있고, 아니면 없다). 등록하는 자리가 static_assert 로 본다. */
        template <typename TService>
        constexpr bool matches() const
        {
            return isCarried() == isDeclaredBy<TService>();
        }

    private:
        constexpr SubsystemSimulationState( SubsystemSimulationStateKind kind, uint32 version )
            : _kind{ kind }
            , _version{ version }
        {
        }

    private:
        SubsystemSimulationStateKind _kind;
        uint32                       _version;
    };

    /** @struct SubsystemSimulationEntry @brief 덩이 코덱(`SubsystemSimulationChunks`)이 걷는 서브시스템 하나와 그 선언입니다. 넘긴 차례가 덩이 차례다. */
    struct SubsystemSimulationEntry
    {
        Subsystem*               _pSubsystem;
        SubsystemSimulationState _state;
    };
} // namespace sw
