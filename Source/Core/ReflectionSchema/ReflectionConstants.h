/**
 * @file ReflectionConstants.h
 * @brief Reflection 서브시스템이 쓰는 상수 · 데이터 테이블과 이름 규칙, 스키마 열거(`ContainerCategory` · `FunctionNetRole`)입니다.
 * @details 반사 코드 생성기(ReflectionParser)는 Core 만 링크하므로 생성기와 런타임(Foundation/Reflection)이 함께 지키는 규칙은 이 헤더의 inline 함수로 둔다.
 */
#pragma once
#include "Core/Base/CharUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Serialization/ReadLimits.h"

namespace sw::constant::reflection
{
    /** @brief 기본 카테고리 이름입니다. */
    inline constexpr const utf8* kDefaultCategory = "General";
    /** @brief C++ 스코프 구분자입니다. */
    inline constexpr const utf8* kScopeDelimiter = "::";
    /** @brief 열거형 기본 폴백 이름입니다. */
    inline constexpr const utf8* kNone = "None";
    /** @brief 플래그 결합 구분자입니다. */
    inline constexpr const utf8* kFlagSeparator = " | ";
    /** @brief 맵 컨테이너 요소 멤버명입니다. */
    inline constexpr const utf8* kMappedType = "mapped_type";
    /** @brief 시퀀스 컨테이너 요소 멤버명입니다. */
    inline constexpr const utf8* kValueType = "value_type";
    /** @brief 소규모 프로퍼티/메서드 목록 선형 탐색 임계값입니다. */
    inline constexpr size_t kLinearSearchThreshold = 4;
    /**
     * @brief 부모 체인을 걸을 때의 걸음 상한입니다.
     * @details `_parentFullyQualifiedName` 은 코드젠이 적는 값이지만 `registerClass` 는 공개 API 라 순환(A→B→A)을
     *          막지 못합니다. 방문 목록을 힙에 만들어 막는 대신 걸음 수를 세면, 캐스트 한 번에 할당이
     *          없고 순환이어도 여기서 멈춥니다. 실제 체인은 다섯을 넘지 않습니다. 깊이 칸은 사슬 배열(`TypeChain`)의 칸 수이기도 하다.
     */
    inline constexpr ReadLimits kParentChainLimits = ReadLimits::depthOnly( 32 );
    /**
     * @brief 값 하나를 걸을 때(구조체 값 · 시퀀스 원소로 내려가기) 중첩 깊이의 상한입니다.
     * @details 재귀 데이터(`struct Node { vector<Node> _listChild; }`)는 데이터가 깊이를 정해 상한에 닿을 수 있다. 닿으면 걷기 · 검증은 오류로 알리고 멈춘다.
     *          조용히 끝내면 저장이 칸을 빠뜨리고 검증이 통과로 끝난다. 타입 그래프의 순환 막기(값 타입이 서로를 담는 사슬 — 상태 배치 해시 · 상태 읽기 포함)도 이 상한을 쓴다.
     */
    inline constexpr ReadLimits kValueLimits = ReadLimits::depthOnly( 32 );
    /**
     * @brief 형식 하나가 (조상 포함) 내보내는 리플렉션 인터페이스(`PROPERTY( Interface = I )`)의 상한입니다.
     * @details 찾기는 표를 선형으로 본다 — 상한이 작아야 컴포넌트마다 몇 칸 비교로 끝난다(언리얼 `UClass::Interfaces` 도 보통 한두 칸이다).
     */
    inline constexpr uint32 kMaxInterfaceCount = 4;
    /**
     * @brief 조상 표의 칸 수입니다. 이 깊이까지의 타입은 상속 검사가 O(1) 입니다.
     * @details HotSpot 의 primary supers display 와 같은 방식입니다. 타입마다 루트부터 자기까지의 이름을
     *          깊이 순서로 적어 두면 "T 가 U 의 자손인가" 는 `표[U 의 깊이] == U 의 이름` 한 번입니다. 이보다
     *          깊은 사슬은 표 없이 부모 포인터를 걷습니다. 실제 사슬은 다섯을 넘지 않습니다.
     */
    inline constexpr uint32 kAncestorDisplayDepth = 8;
    /** @brief 조상 표를 아직 세우지 않았다는 깊이 표시입니다. 첫 상속 검사가 세웁니다. */
    inline constexpr uint8 kAncestorDepthUnknown = 0xFF;
    /** @brief 조상 표를 세울 수 없다는 깊이 표시입니다(이름 없음 · 순환 · 표보다 깊은 사슬). 등록 · 해제가 다시 비웁니다. */
    inline constexpr uint8 kAncestorDepthNone = 0xFE;
} // namespace sw::constant::reflection

namespace sw
{
    /// @brief 컨테이너 종류입니다. 목록은 PredefinedContainerCategory.xxx 에 있습니다.
    enum class ContainerCategory : uint8
    {
#define REGISTER_CONTAINER_CATEGORY( Name ) Name,
#include "Core/ReflectionSchema/PredefinedContainerCategory.xxx"

#undef REGISTER_CONTAINER_CATEGORY
        Count, ///< 종류 수(이름 표의 크기). 리플렉션 데이터에 적지 않는다
    };

    /// @brief 함수의 네트워크 역할입니다. 목록은 PredefinedFunctionNetRole.xxx 에 있습니다.
    enum class FunctionNetRole : uint8
    {
#define REGISTER_FUNCTION_NET_ROLE( Name ) Name,
#include "Core/ReflectionSchema/PredefinedFunctionNetRole.xxx"

#undef REGISTER_FUNCTION_NET_ROLE
    };

    /** @brief 반사 이름을 자르고 데이터 속성 이름으로 바꿉니다. */
    struct ReflectionNameUtil
    {
        /**
         * @brief 정규 이름(`sw::EState::Idle`)의 마지막 범위 이름(`Idle`)입니다. 구분자가 없거나 끝에 있으면 그대로 돌려줍니다.
         * @details 레지스트리의 잎 이름 찾기와 ReflectionParser(`TypeSpelling::getScopeLeaf`)가 이 규칙 하나를 쓴다. 파서가 링크 없이 읽게 헤더의 constexpr 로 둔다.
         */
        [[nodiscard]] static constexpr string_view getScopeLeaf( const string_view fullyQualifiedName ) noexcept
        {
            const size_t last = fullyQualifiedName.rfind( constant::reflection::kScopeDelimiter );
            return ( last != string_view::npos && last + 2 < fullyQualifiedName.size() ) ? fullyQualifiedName.substr( last + 2 ) : fullyQualifiedName;
        }

        /**
         * @brief 칸 이름 @p name 의 직렬화 키(XML 속성 · JSON 키)입니다. 직접 적은 이름(`PROPERTY( Name = "bSrgb" )`)은 그대로 두고, C++ 칸 이름(`_` 로 시작)은 `_` 를 떼며 불리언 `_b<X>` 는 `x` 입니다.
         * @details `_` 로 시작하는 바깥 키(유니티 `_Color`)는 `PROPERTY( ExternalKey = "_Color" )` 로 적고, 그 칸은 이 규칙을 거치지 않는다(`PropertyInfo::_bExternalKey`).
         *          런타임 XML 읽기(`XMLFields`)와 생성기의 속성 이름 목록이 이 규칙 하나를 쓴다.
         */
        [[nodiscard]] static string makePropertyAttributeName( string_view name )
        {
            if ( name.empty() || name.front() != '_' )
                return string( name );
            name.remove_prefix( 1 );
            const bool bBooleanPrefix = name.size() > 1 && name[0] == 'b' && CharUtil::isUpper( name[1] );
            if ( bBooleanPrefix == false )
                return string( name );
            string attribute( name.substr( 1 ) );
            attribute[0] = CharUtil::toLower( attribute[0] );
            return attribute;
        }

        /** @brief 문자열로 변환합니다. 소스 철자 읽기 · 생성 코드 식 · 래퍼 줄기는 반사 코드 생성기가 가진다. */
        static const utf8* toString( const ContainerCategory category ) noexcept
        {
            switch ( category )
            {
#define REGISTER_CONTAINER_CATEGORY( Name ) \
    case ContainerCategory::Name:           \
        return #Name;
#include "Core/ReflectionSchema/PredefinedContainerCategory.xxx"

#undef REGISTER_CONTAINER_CATEGORY
                case ContainerCategory::Count:
                    break;
            }
            return constant::reflection::kNone;
        }

        /** @brief 문자열로 변환합니다. 소스 철자 읽기 · 생성 코드 식은 반사 코드 생성기가 이 글로 만든다. */
        static const utf8* toString( const FunctionNetRole role ) noexcept
        {
            switch ( role )
            {
#define REGISTER_FUNCTION_NET_ROLE( Name ) \
    case FunctionNetRole::Name:            \
        return #Name;
#include "Core/ReflectionSchema/PredefinedFunctionNetRole.xxx"

#undef REGISTER_FUNCTION_NET_ROLE
            }
            return "Local";
        }
    };
} // namespace sw
