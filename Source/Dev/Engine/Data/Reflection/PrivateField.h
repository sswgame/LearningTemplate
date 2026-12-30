/**
 * @file PrivateField.h
 * @brief 개발 도구 · 에디터가 런타임 형식의 비공개 멤버 하나를 읽는(개발 명령은 고치는) 상수입니다. 멤버 포인터를 묶으므로 이름 · 대상 형식이 어긋나면 컴파일이 멈추고, 값 형식은 멤버 선언에서 받아 어긋날 수 없습니다.
 * @details 도구만 읽는 값에 런타임 getter · friend · 리플렉션 표지를 두지 않는다. 읽는 .cpp 의 익명 이름공간에 기본 템플릿 하나를 두고, 멤버마다 한 문장으로 특수화한다.
 *          @code
 *          template <typename TName>
 *          constexpr UnboundPrivateField kAnimationWatchField{};
 *          template <>
 *          constexpr PrivateField<&AnimationSubsystem::_activeMeshCount> kAnimationWatchField<struct ActiveMeshCount>{};
 *          // 읽기: kAnimationWatchField<ActiveMeshCount>.read( subsystem )
 *          @endcode
 *          명시적 특수화 선언에 적은 이름은 접근 검사를 받지 않는다(C++20 [temp.spec], P0692R1. clang 은 14 부터이고 C++17 모드도 같다: https://clang.llvm.org/cxx_status.html).
 *          예외인 초기값 · 함수 몸통에는 `&형식::_멤버` 를 적지 못하므로 멤버 포인터를 상수의 형식에 싣는다. 특수화는 기본 템플릿과 같은 이름공간에 있어야 해서 기본 템플릿을
 *          이 헤더에 두지 않는다. 유니티 빌드에서 겹치지 않게 기본 템플릿 이름은 파일마다 다르게 짓는다.
 *          비트 필드는 주소가 없어 묶지 못한다(컴파일 오류). 그 깃발은 멤버에 `PROPERTY( NoSave )` 를 달고 이름으로 읽는다(`ReflectedFieldRead::read<bool>`, 이름이 틀리면 읽을 때 치명 오류다).
 *          언리얼 `GET_MEMBER_NAME_CHECKED` 는 이름을 컴파일 때 보지만 접근 검사를 받아 비공개 멤버에 못 쓴다.
 */
#pragma once

namespace sw
{
    /** @brief 멤버를 아직 묶지 않은 자리입니다. 읽는 함수가 없어 특수화를 빠뜨린 이름을 읽으면 컴파일이 멈춘다. */
    struct UnboundPrivateField
    {
    };

    /** @brief 데이터 멤버 @p kMember 하나를 읽습니다(파일 머리말). 값 형식은 멤버의 선언에서 받는다. 받는 쪽 변수의 형식은 getter 를 부를 때처럼 C++ 변환 규칙을 따른다(산술 형식끼리는 변환된다). */
    template <auto kMember>
    struct PrivateField;

    template <typename TObject, typename TValue, TValue TObject::* kMember>
    struct PrivateField<kMember>
    {
        using Object = TObject;

        constexpr const TValue& read( const TObject& object ) const { return object.*kMember; }
        /** @brief 멤버를 고칠 참조입니다. 짝 클래스(`DevEntryExtension`)의 개발 명령이 상태를 바꿀 때만 쓴다 — 감시 값과 화면은 `read` 다. */
        constexpr TValue& edit( TObject& object ) const { return object.*kMember; }
    };
} // namespace sw
