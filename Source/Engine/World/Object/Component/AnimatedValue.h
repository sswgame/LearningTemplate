/**
 * @file AnimatedValue.h
 * @brief 시퀀서 · 트윈 · UI 애니메이션이 움직이는 값 하나(`AnimatedValue`)와, 리플렉션 객체의 프로퍼티 경로를 그 값으로 읽고 쓰는 일(`AnimatedPropertyUtil`)입니다.
 * @details 컴포넌트는 형식을 리플렉션에 등록하면 곧 움직일 수 있다(언리얼 Sequencer 의 프로퍼티 트랙 · 유니티 AnimationClip 바인딩). 리플렉션 칸이 아닌 값(머티리얼 ·
 *          이펙트 파라미터, 위젯 트리)은 그 컴포넌트가 `Component::readAnimatedValue` · `writeAnimatedValue` 를 재정의한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

namespace sw
{
    class Component;
    class GameObject;
    class hashed_string;
    struct float4;
    struct TypeInfo;
    enum class ReflectBuiltinIndex : uint8;

    /** @brief 움직이는 값 하나입니다. 성분(벡터 · 색은 3 ~ 4 개)마다 커브 채널 하나가 붙습니다. */
    struct SW_API AnimatedValue
    {
        static constexpr uint32 kMaxChannelCount = 4;

        float64 _arrChannel[kMaxChannelCount]{};
        uint32  _channelCount{ 0 };
        bool    _bStep{ false };  ///< bool · 정수 · 열거 — 키 사이를 섞지 않고 앞 키의 값을 쓴다
        bool    _bUnset{ false }; ///< 덮어쓰지 않은 값(파라미터 덮어쓰기) — 쓰면 덮어쓰기를 지운다

        /** @brief 네 성분을 모두 싣습니다. 섞는 채널 수는 @p channelCount 입니다. */
        static AnimatedValue makeFromFloat4( const float4& value, uint32 channelCount, bool bUnset );
        /** @brief 네 채널을 `float4` 로 좁힙니다. */
        float4 toFloat4() const;
    };

    /** @brief 리플렉션 객체의 `필드[.필드…]` 경로를 움직이는 값으로 읽고 쓰는 도우미입니다. */
    struct SW_API AnimatedPropertyUtil
    {
        /** @brief 성분으로 섞는 내장 타입의 성분 수입니다(실수 1, 벡터 · 색 2 ~ 4, 각도 1). 정수 · 불리언 · 쿼터니언 · 그 밖은 0 입니다. */
        static uint32 findInterpolatedCount( ReflectBuiltinIndex builtinIndex );
        /** @brief `findInterpolatedCount` 가 센 성분을 @p pValue 에서 읽습니다. */
        static void readComponents( ReflectBuiltinIndex builtinIndex, uint32 count, const void* pValue, float32* pOutArrComponent );
        /** @brief 성분을 @p pValue 에 씁니다. 바뀌었으면 true 입니다. */
        [[nodiscard]] static bool writeComponents( ReflectBuiltinIndex builtinIndex, uint32 count, void* pValue, const float32* pArrComponent );

        /**
         * @brief @p pRoot(형식 @p type)의 @p path 를 읽습니다. 중간 칸은 반사 구조체, 잎은 수 · bool · 열거 · 벡터 · 색 · 각도여야 합니다.
         * @return 경로가 없거나 움직일 수 없는 형식이면 false 입니다.
         */
        [[nodiscard]] static bool read( const TypeInfo& type, const void* pRoot, string_view path, AnimatedValue& outValue );
        /**
         * @brief @p value 를 씁니다(성분이 모자라면 앞 성분만 쓴다). 그 형식이 담지 못하는 값(정수 범위 밖 · 없는 열거자)은 쓰지 않습니다.
         * @param outRootName 바뀌었을 때 경로의 첫 칸 이름입니다(`Component::onPropertyChanged` 에 넘긴다).
         * @return 값이 바뀌었으면 true 입니다.
         */
        [[nodiscard]] static bool write( const TypeInfo& type, void* pRoot, string_view path, const AnimatedValue& value, hashed_string& outRootName );

        /**
         * @brief `<컴포넌트>.<경로>`(@p componentPath)의 컴포넌트를 @p object 에서 찾습니다. 시퀀서 프로퍼티 트랙과 `TweenComponent` 가 같은 표기를 쓴다.
         * @param outPath 컴포넌트 이름 뒤의 경로입니다(@p componentPath 의 뒷부분을 가리킨다).
         * @return 점이 없거나 컴포넌트가 없으면 nullptr 입니다.
         */
        [[nodiscard]] static Component* findComponent( const GameObject& object, string_view componentPath, string_view& outPath );
    };
} // namespace sw
