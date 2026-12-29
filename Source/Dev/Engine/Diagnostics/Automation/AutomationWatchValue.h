/**
 * @file AutomationWatchValue.h
 * @brief 자동화 감시 값이 내는 값 하나(`AutomationWatchValue`)입니다. 시나리오의 `<Expect watch="…">` 가 이 값을 견줍니다.
 * @details 한 프로세스 재생의 세션(`NetSimulationHarness.h` 의 `INetSimulationSession::readValue`)도 이 형식으로 값을 낸다. 배포는 짓지 않는다.
 *          등록 항목 · 등록 매크로는 `AutomationWatchRegistration.h`, 질의 · 대상 고르기 · 읽기는 `AutomationWatchRegistry.h` 에 있다
 *          (언리얼도 자동화 테스트 실행기는 Developer 모듈에 둔다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/string.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/ReflectTypeName.h"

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
     *          글의 종류는 글 스스로 말한다(뷰모델 글 칸과 같은 꼴). 표의 글은 현지화 메시지(`LocalizedMessage`)라 `setText` 가 화면의 글 위젯처럼 풀고, 그대로 보일 글은
     *          `LocalizedMessage::literal` 이나 맨 글이다. 맨 글은 키로 찾지 않는다 — 감시 글은 대부분 식별자(위젯 · 상태 이름)라 원문이 곧 키인 표와 겹친다.
     *          글 칸은 비공개라 `setText` 를 지나지 않은 메시지 본문은 감시 값이 될 수 없다.
     */
    struct AutomationWatchValue
    {
        float64 _number{ 0.0 };
        bool    _bText{ false };

        const string& getText() const { return _text; }
        void          setNumber( float64 number )
        {
            _number = number;
            _bText  = false;
        }
        /** @brief 정수 · bool 은 부르는 쪽이 `float64` 로 바꾸지 않고 그대로 넘긴다(`setNumber( count )`, `setNumber( bPlaying )`). */
        template <typename T, std::enable_if_t<std::is_integral_v<T>, int> = 0>
        void setNumber( T number )
        {
            setNumber( static_cast<float64>( number ) );
        }
        template <typename E, std::enable_if_t<std::is_enum_v<E>, int> = 0>
        void setNumber( E ) = delete; // 열거는 setEnum — 번호는 열거자가 끼면 밀린다
        void setText( string_view text )
        {
            if ( LocalizedMessage::isMessage( text ) )
                _text = LocalizedText::resolveNow( text );
            else
                _text.assign( text ); // 임시 string 을 짓지 않고 기존 버퍼를 재사용한다(대기 프레임마다 읽는 값)
            _bText = true;
        }
        /** @brief 열거자 @p value 의 이름(`ENUM()`)을 글로 냅니다. `ENUM()` 이 없거나 범위 밖이면 그 사실을 적은 글이라 `is` 비교가 진다. */
        template <typename E>
        void setEnum( E value )
        {
            static_assert( std::is_enum_v<E>, "setEnum takes an ENUM() enum" );
            setEnumValue( ReflectTypeName::typeFullyQualifiedName<E>(), static_cast<int64>( value ) );
        }
        /** @brief 게터 값 하나를 씁니다. 열거는 이름(`setEnum`), 글은 글(`setText`), 수 · bool 은 수입니다(컴포넌트 · 패널 게터 감시 값이 함께 씁니다). */
        template <typename TValue>
        void setValue( const TValue& value )
        {
            if constexpr ( std::is_enum_v<TValue> )
                setEnum( value );
            else if constexpr ( std::is_convertible_v<const TValue&, string_view> )
                setText( value );
            else
                setNumber( static_cast<float64>( value ) );
        }
        /** @brief 개발 전용 칸(`DevCounter`)은 센 수를 씁니다. */
        void setValue( const DevCounter& counter ) { setNumber( counter.get() ); }

        /**
         * @brief 등록 매크로가 감시 함수를 이 값을 쓰는 꼴로 맞춥니다. 수만 내는 함수는 `float64&` 로 적어도 된다(대부분의 감시 값).
         * @details 열거를 내는 함수는 `AutomationWatchValue&` 를 받아 `setEnum` 을 부른다. 등록 항목의 함수 꼴은 하나라 레지스트리 · 실행기가 수 · 글을 가르지 않는다.
         */
        template <auto TFunction>
        [[nodiscard]] static bool readManagerWatch( const GameObjectManager* pManager, AutomationWatchValue& outValue )
        {
            return readWatch<TFunction>( outValue, pManager );
        }

        template <auto TFunction>
        [[nodiscard]] static bool readSceneWatch( const SceneIterationKey& key, const GameObjectManager* pManager, AutomationWatchValue& outValue )
        {
            return readWatch<TFunction>( outValue, key, pManager );
        }

        /** @brief @p TFunction 이 `AutomationWatchValue&` 를 받으면 그대로 부르고, `float64&` 를 받으면 수를 받아 담습니다. 컴포넌트 감시 값(`AutomationComponentWatch`)도 이것을 씁니다. */
        template <auto TFunction, typename... TArgs>
        [[nodiscard]] static bool readWatch( AutomationWatchValue& outValue, const TArgs&... args )
        {
            if constexpr ( std::is_invocable_v<decltype( TFunction ), TArgs..., AutomationWatchValue&> )
            {
                return TFunction( args..., outValue );
            }
            else
            {
                float64 number = 0.0;
                if ( TFunction( args..., number ) == false )
                    return false;
                outValue.setNumber( number );
                return true;
            }
        }

    private:
        SW_DEV_ENGINE_API void setEnumValue( const hashed_string& enumTypeFullyQualifiedName, int64 value );

    private:
        string _text{};
    };
} // namespace sw
