/**
 * @file AutomationWatchValue.h
 * @brief 자동화 감시 값이 내는 값 하나(`AutomationWatchValue`)입니다. 시나리오의 `<Expect watch="…">` 가 이 값을 견줍니다.
 * @details 배포 키트(`NetSimHarness.h` 의 `INetSimSession::readValue`)와 게임 NetSim 세션이 이 형식으로 값을 내므로 Engine 에 둔다.
 *          등록 항목 · 등록 매크로는 `EngineDev/Automation/AutomationWatchRegistration.h`, 질의 · 대상 고르기 · 읽기는 `EngineDev/Automation/AutomationWatchRegistry.h` 에 있다
 *          (언리얼도 자동화 테스트 실행기는 Developer 모듈에 둔다).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Foundation/SceneIterationKey.h"
#include "Engine/Reflection/TypeFqn.h"

#include <type_traits>

namespace sw
{
    class GameObjectManager;

    /**
     * @struct AutomationWatchValue
     * @brief 감시 값이 내는 값 하나입니다. 수(`near` · `atLeast` 등으로 비교)나 글(`is` 로 비교 — AI 상태 · 일정 활동 이름)입니다.
     * @details 수 값도 `is` 로 비교할 수 있다(실행기가 끝의 0 을 정리한 글로 바꿔 비교한다). 글 값은 수 비교를 할 수 없다.
     *          열거는 `setEnum` 으로 열거자 이름(`ENUM()`)만 낸다. 번호를 내면 열거자가 끼거나 빠질 때 시나리오의 `equals="N"` 이 조용히 다른 값을 기다린다
     *          (언리얼 Automation 도 열거를 `UEnum::GetNameStringByValue` 글로 견준다). 그래서 열거를 `setNumber` 에 넘기는 호출은 컴파일되지 않는다.
     */
    struct AutomationWatchValue
    {
        string  _text{};
        float64 _number{ 0.0 };
        bool    _bText{ false };

        void setNumber( float64 number )
        {
            _number = number;
            _bText  = false;
        }
        template <typename E, std::enable_if_t<std::is_enum_v<E>, int> = 0>
        void setNumber( E ) = delete; // 열거는 setEnum — 번호는 열거자가 끼면 밀린다
        void setText( string_view text )
        {
            _text  = string( text );
            _bText = true;
        }
        /** @brief 열거자 @p value 의 이름(`ENUM()`)을 글로 냅니다. `ENUM()` 이 없거나 범위 밖이면 그 사실을 적은 글이라 `is` 비교가 진다. */
        template <typename E>
        void setEnum( E value )
        {
            static_assert( std::is_enum_v<E>, "setEnum takes an ENUM() enum" );
            setEnumValue( typeFqn<E>(), static_cast<int64>( value ) );
        }

        /**
         * @brief 등록 매크로가 감시 함수를 이 값을 쓰는 꼴로 맞춥니다. 수만 내는 함수는 `float64&` 로 적어도 된다(대부분의 감시 값).
         * @details 열거를 내는 함수는 `AutomationWatchValue&` 를 받아 `setEnum` 을 부른다. 등록 항목의 함수 꼴은 하나라 레지스트리 · 실행기가 수 · 글을 가르지 않는다.
         */
        template <auto TFunction>
        [[nodiscard]] static bool readManagerWatch( const GameObjectManager* pManager, AutomationWatchValue& outValue )
        {
            if constexpr ( std::is_invocable_v<decltype( TFunction ), const GameObjectManager*, AutomationWatchValue&> )
            {
                return TFunction( pManager, outValue );
            }
            else
            {
                float64 number = 0.0;
                if ( TFunction( pManager, number ) == false )
                    return false;
                outValue.setNumber( number );
                return true;
            }
        }

        template <auto TFunction>
        [[nodiscard]] static bool readSceneWatch( const SceneIterationKey& key, const GameObjectManager* pManager, AutomationWatchValue& outValue )
        {
            if constexpr ( std::is_invocable_v<decltype( TFunction ), SceneIterationKey, const GameObjectManager*, AutomationWatchValue&> )
            {
                return TFunction( key, pManager, outValue );
            }
            else
            {
                float64 number = 0.0;
                if ( TFunction( key, pManager, number ) == false )
                    return false;
                outValue.setNumber( number );
                return true;
            }
        }

    private:
        SW_API void setEnumValue( const hashed_string& enumTypeFqn, int64 value );
    };
} // namespace sw
