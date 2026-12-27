/**
 * @file ModuleObjectAutoRegister.h
 * @brief 이미지의 지연 정적 등록자의 공통 바탕입니다. 모듈을 올릴 때 붙고 내리기 전에 떨어집니다.
 * @details 사슬이 Core 에 있어 Foundation · Engine · 편집기 · 키트의 표가 같은 길을 쓸 수 있다(언리얼 `FCompiledInDefer` 처럼 로더가 이미지의 등록을 걷는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/RegistrationChain.h"

namespace sw
{
    class ISubsystemLocator;

    /** @brief 모듈을 올린 쪽이 등록자를 붙이는 차례입니다(`ModuleObjectAutoRegister::getAttachStage`). 떼기는 거꾸로다. */
    enum class ModuleObjectAttachStage : uint8
    {
        BeforeTypes,     ///< 타입 · 전역 변수보다 먼저 붙고 그것을 걷은 뒤 뗀다. 정적 등록자(`StaticAutoRegister`)의 차례다(타입 등록이 편집기 메타데이터 표를 읽는다)
        AfterSubsystems, ///< 모듈 서브시스템이 선 뒤 붙고 그것을 내리기 전에 뗀다(레지스트리가 모듈 서브시스템일 수 있다)
    };

    /** @brief 등록자를 사슬에 다는지입니다(`ModuleObjectAutoRegister` 생성자). */
    enum class ModuleObjectAttachTiming : uint8
    {
        Deferred,  ///< 사슬에 달고, 모듈을 올린 쪽이 붙인다
        Immediate, ///< 달지 않고 파생이 만들 때 스스로 붙는다(모듈 로더 밖에서 만든 정적 등록자)
    };

    /**
     * @class ScopedModuleLibraryLoad
     * @brief 모듈 로더가 이미지를 올리는(`DynamicLibrary::loadAt`) 동안 잡는 구간입니다. 이 구간에서 만든 정적 등록자(`StaticAutoRegister`)만 사슬에 달려 모듈 등록 때 붙는다.
     * @details 구간 밖에서 만든 것(실행 파일과 링크로 함께 오른 이미지의 정적 초기화, 실행 중 만든 지역 등록자)은 만들 때 붙는다. 엔진 기동 전에 읽는 표(명령줄 · 커맨드렛 ·
     *          렌더 진단 · 모듈 여는 방식)는 그 이미지들이 채운다. 모듈 이미지는 내려갈 수 있어 로더가 붙이고 떼는 때를 정한다. 옛 이미지를 뗀 뒤 새 이미지를 붙이므로 같은 이름이 겹치지 않는다.
     *          구간은 스레드마다다(정적 초기화는 이미지를 올리는 스레드에서 돈다). 언리얼은 compiled-in 등록을 모두 미루고(`FCompiledInDefer`) 기동 전 표를 따로 둔다.
     */
    class SW_API ScopedModuleLibraryLoad final
    {
    public:
        ScopedModuleLibraryLoad();
        ~ScopedModuleLibraryLoad();
        ScopedModuleLibraryLoad( const ScopedModuleLibraryLoad& )            = delete;
        ScopedModuleLibraryLoad& operator=( const ScopedModuleLibraryLoad& ) = delete;

        /** @brief 이 스레드가 지금 모듈 이미지를 올리는 중인가입니다. */
        [[nodiscard]] static bool isActive();
    };

    /**
     * @class ModuleObjectAutoRegister
     * @brief 이미지의 정적 객체로 두면 링크 때 목록(`getChain`)에 달리고, 모듈을 올린 쪽이 걷어 모듈 이름과 함께 붙이며(`attach`), 내리기 전에 뗍니다(`detach`).
     * @details 타입 등록자(`TypeAutoRegister`) · 전역 변수 등록자와 같은 길이다(`engine::ModuleRegistrationUtil::registerModuleTypes` · `ModuleRegistrationUtil::unregisterModuleTypes`).
     *          만들 때 바로 레지스트리에 오르지 않으므로 핫 리로드가 새 이미지를 먼저 올려 두어도 옛 이미지의 같은 id 와 부딪히지 않고, 떼기는 이미지 코드가 아직
     *          살아 있고 로더 잠금 밖일 때 일어나 레지스트리가 그 등록으로 만든 인스턴스를 그 자리에서 거둔다 — 코드 주소로 고르는 일이 없다.
     *          엔진을 세우지 않는 실행(Core 테스트 러너 · Programs)은 모듈 로더를 거치지 않으므로 정적 등록자가 사슬에 달리지 않고 만들 때 붙는다.
     *          엔진 범위에서 레지스트리를 찾는 등록자(편집기 확장 · 모듈 항목)는 늘 사슬에 달려 엔진이 걷어야 붙는다. 스레드: 모듈을 올리고 내리는 스레드만 부른다.
     */
    class SW_API ModuleObjectAutoRegister // NOLINT(cppcoreguidelines-virtual-class-destructor): 아래 소멸자 주석의 까닭으로 protected 이면서 가상이다
    {
    public:
        /** @brief 아직 아무도 걷어 가지 않은 등록자들의 사슬입니다(Core 를 담은 이미지 하나가 가집니다. 개발 구성은 Engine.dll). 걷어 간 쪽이 비웁니다(`takeAll`). 나중에 만든 것이 앞입니다. */
        static RegistrationChain<ModuleObjectAutoRegister>& getChain();

        ModuleObjectAutoRegister( const ModuleObjectAutoRegister& )            = delete;
        ModuleObjectAutoRegister& operator=( const ModuleObjectAutoRegister& ) = delete;

        /** @brief 목록의 다음(먼저 만든 쪽)입니다. */
        ModuleObjectAutoRegister* getNext() const { return _pNext; }
        /** @brief 레지스트리에 올립니다. 모듈을 올린 쪽이 부릅니다(떼고 같은 이미지로 다시 올리면 다시 부른다). */
        virtual void attach( const ISubsystemLocator& scope ) = 0;
        /** @brief 레지스트리에서 뺍니다. 붙인 등록자만, 모듈을 내리기 전에 한 번 부릅니다. 뺀 등록으로 만든 인스턴스는 레지스트리가 이 안에서 거둔다. */
        virtual void detach( const ISubsystemLocator& scope ) = 0;
        /**
         * @brief 떼는 차례입니다(`attach` · `detach` 의 @p scope 는 엔진 범위다 — 레지스트리를 여기서 찾는다. 게임 창구는 모듈을 올리는 때 아직 묶이지 않았다). 한 모듈의 등록자는 작은 차례부터, 같은 차례 안에서는 붙인 역순으로 뗍니다.
         * @details 다른 등록의 인스턴스가 쓰는 것(편집기 확장 서브시스템)은 1 을 돌려 쓰는 쪽(패널 · 명령)이 먼저 내려가게 한다.
         */
        virtual uint32 getDetachPass() const { return 0; }
        /** @brief 붙는 차례입니다. 기본은 모듈 서브시스템이 선 뒤입니다. */
        virtual ModuleObjectAttachStage getAttachStage() const { return ModuleObjectAttachStage::AfterSubsystems; }

    protected:
        explicit ModuleObjectAutoRegister( ModuleObjectAttachTiming attachTiming = ModuleObjectAttachTiming::Deferred ) noexcept; // 사슬에 다는 일뿐이다(할당 없음)
        virtual ~ModuleObjectAutoRegister() = default;                                                                            // 파생(`StaticAutoRegister`)이 다시 기반이 되고 `optional` 에 담겨 소멸자가 직접 불린다. 가상이 아니면 파생의 파생을 그 형식으로 지울 때 덜 지운다

    private:
        ModuleObjectAutoRegister* _pNext;
    };
} // namespace sw
