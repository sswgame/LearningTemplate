/**
 * @file TestStepContext.h
 * @brief 여러 프레임에 걸쳐 도는 단계형 케이스(`SW_TEST_CASE_STEPPED`)의 단계 결과와 케이스 하나의 단계 상태입니다.
 * @details 단계형 케이스는 프레임마다 한 번 불리고 "다음 프레임에 다시" · "호스트가 멈춘 뒤 다시" · "끝" 가운데 하나를 돌려준다. 실행기(`TestRunner::run`)는 단계 사이에
 *          부르는 쪽이 준 호스트 프레임 디스패처(`TestRunParams::_hostFrameDispatcher`)로 프레임을 돌린다. 언리얼 Automation 의 latent command(`ADD_LATENT_AUTOMATION_COMMAND`)가
 *          `Update` 가 true 를 낼 때까지 엔진 틱마다 불리는 자리다. 벽시계 대기(`FWaitLatentCommand`)는 두지 않고, 기다림은 프레임 진행과 조건뿐이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/SourceLocation.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/SubsystemCollection.h"

namespace sw::test
{
    /** @brief 단계형 케이스 한 단계의 결과입니다. */
    enum class TestStep : uint8
    {
        Continue = 0, ///< 다음 프레임에 다시 부른다. 프레임 자체가 테스트 내용일 때(매 프레임 크기 바꾸기, "다음 프레임에 그려졌다")와 조건을 직접 볼 때 쓴다
        WaitStable,   ///< 호스트가 멈춘 뒤 다시 부른다(에디터는 `EditorStabilityWait`, 시나리오 `<EditorWaitStable/>` 와 같은 판정). 앞 단계가 낳은 일을 기다릴 때 쓰며 프레임 수를 어림하지 않는다
        Done          ///< 끝났다
    };

    /**
     * @class TestStepContext
     * @brief 단계형 케이스 하나가 도는 동안의 상태입니다. 몇 번째 단계인지와, 케이스가 여러 프레임에 걸쳐 들고 가는 프로브 상태를 담습니다.
     * @details 실행기가 케이스마다 새로 만든다. 프로브 상태(`getTestState`)는 이 객체가 소유하므로 앞 케이스나 앞 실행의 값이 새지 않고, 도중에 끝나도 따로 비울 곳이 없다.
     *          `.cpp` 의 함수 정적 지역으로 프로브를 두지 않는다(서비스 접근 게이트가 못 보는 숨은 전역이 된다).
     */
    class SW_API TestStepContext
    {
    public:
        /** @param location 케이스를 정의한 자리. `expect` 의 실패 줄이 이 자리를 가리킨다. */
        explicit TestStepContext( SourceLocation location );
        /** @brief 남은 프로브 상태를 `clearTestState` 와 같은 차례(늦게 만든 것부터)로 놓습니다. */
        ~TestStepContext() { clearTestState(); }
        TestStepContext( const TestStepContext& )            = delete;
        TestStepContext& operator=( const TestStepContext& ) = delete;

        /** @brief 이 케이스의 몇 번째 단계인지 반환합니다. 0 부터 시작하며 단계 하나가 호스트 프레임 하나입니다. */
        uint32 getStepIndex() const { return _stepIndex; }

        /** @brief @p bCondition 이 거짓이면 케이스 실패로 적습니다(`SW_EXPECT_TRUE` 와 같은 단언이고 글 끝에 단계 번호를 붙인다). 조건을 그대로 반환합니다. */
        bool expect( bool bCondition, const utf8* pWhat );

        /** @brief 실행기가 단계를 하나 넘깁니다. */
        void advanceStep() { ++_stepIndex; }
        /**
         * @brief 실행기가 마지막 단계 뒤에 프로브 상태를 놓습니다. 본문과 같은 호스트 스레드에서 부른다(프로브 소멸자가 호스트 쪽 콜백 · 등록을 되돌린다).
         * @details 늦게 만든 상태부터 놓는다(지역 변수의 소멸 차례). 뒤 상태는 앞 상태가 바꿔 단 콜백 위에 제 것을 걸었을 수 있어, 앞 것부터 되돌리면 뒤 것이 놓인 상태를
         *          가리키는 콜백을 되살린다. 칸은 목록에서 떼어 낸 뒤 놓는다 — 소멸자가 `findTestState` 로 목록을 훑어도 이미 놓은 칸을 읽지 않는다.
         */
        void clearTestState()
        {
            while ( _listState.empty() == false )
            {
                shared_ptr<void> pState = std::move( _listState.back()._pState );
                _listState.pop_back();
                pState.reset();
            }
        }

        /**
         * @brief 이 케이스의 @p T 형 프로브 상태입니다. 처음 부르면 기본 생성하고, 케이스가 끝날 때까지(컨텍스트가 사라질 때까지) 같은 객체를 돌려줍니다.
         * @details `T` 는 기본 생성할 수 있어야 한다. 형마다 객체가 하나다. 소멸자가 한 일(등록 해제, 콜백 복원)은 케이스가 어떻게 끝나든 지켜진다.
         */
        template <typename T>
        T& getTestState()
        {
            T* pFound = findTestState<T>();
            if ( pFound != nullptr )
                return *pFound;
            shared_ptr<T> pState = make_shared<T>();
            _listState.push_back( StateSlot{ Hash::computeTypeKey<T>(), pState } );
            return *pState;
        }

        /** @brief 이 케이스가 이미 만든 @p T 형 프로브 상태입니다. 없으면 nullptr 입니다. 케이스 밖에서 불리는 콜백(함수 포인터)이 상태를 찾을 때 씁니다. */
        template <typename T>
        T* findTestState()
        {
            const uint64 typeHash = Hash::computeTypeKey<T>();
            for ( const StateSlot& slot : _listState )
            {
                if ( slot._typeHash == typeHash )
                    return static_cast<T*>( slot._pState.get() );
            }
            return nullptr;
        }

    private:
        struct StateSlot
        {
            uint64           _typeHash;
            shared_ptr<void> _pState;
        };

        vector<StateSlot> _listState;
        SourceLocation    _location;
        uint32            _stepIndex;
    };

    /** @brief 단계형 케이스의 본문입니다. 호스트 프레임마다 한 번 불리고, `Done` 을 돌려주면 끝납니다. */
    using TestStepFunction = TestStep ( * )( TestStepContext& context );

    /**
     * @brief 지금 도는 단계형 케이스의 컨텍스트입니다. 도는 단계형 케이스가 없으면 nullptr 입니다.
     * @details 케이스 밖에서 불리는 콜백(함수 포인터라 상태를 못 받는 ImGui 플랫폼 콜백 같은 것)이 `findTestState<T>()` 로 그 케이스의 프로브 상태를 찾는 길이다.
     */
    [[nodiscard]] SW_API TestStepContext* findRunningStepContext();
} // namespace sw::test
