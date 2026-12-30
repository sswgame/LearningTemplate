/**
 * @file DeclaredName.h
 * @brief 선언 표에 선언된 이름 하나의 강형 키입니다(이름 해시 + 표가 든 철자). 태그(`TagID`)와 게임 플래그(`FlagName`)가 이 형식을 바탕으로 쓴다.
 * @details 값은 표(`DeclaredNameRegistry`)만 만든다. 파생 형식이 생성자를 private 으로 두고 표의 생성 통로(`DeclaredName::Access`)를 friend 로 둔다. 그래서 데이터의 이름은 표의 `resolve` 를 거쳐야 키가 되고,
 *          선언되지 않은 이름(오타)은 빈 키로 조용히 읽히지 않고 로드 오류가 된다. 표마다 형식이 달라 태그와 플래그는 서로 비교 · 대입되지 않는다.
 *          언리얼 `FGameplayTag`(표 `UGameplayTagsManager` 만 만든다)와 같은 꼴이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    template <typename TName>
    class DeclaredNameRegistry;

    /**
     * @class DeclaredName
     * @brief 선언 표 @p TRegistry 의 이름 하나입니다. 기본값은 빈 이름입니다.
     * @tparam TName 이 바탕을 상속하는 이름 형식입니다(선언 결과와 생성 통로가 이 형식의 값을 다룬다).
     * @tparam TRegistry 이 이름을 만드는 선언 표입니다. 표마다 형식이 갈린다.
     */
    template <typename TName, typename TRegistry>
    class DeclaredName
    {
    public:
        using Registry = TRegistry; ///< 이 이름을 만드는 표(직렬화 처리기가 `Registry::resolve` 로 푼다)

        /** @brief 선언 표만 이름 값을 짓는 통로입니다. 정의는 `DeclaredNameRegistry.h` 에 있고 표의 몸통만 부른다. */
        struct Access;

        /** @brief 선언 한 번의 결과입니다. 세션 중에 붙는 팩이 내릴 때 뺄 이름은 `_bAdded` 인 것뿐이다(`DeclarationCatalogSubsystem::removeNames`). */
        struct DeclareResult
        {
            TName _name{};
            bool  _bAdded{ false }; ///< 이 선언이 표에 줄을 새로 더했으면 true. 다른 표가 같은 철자로 먼저 선언했으면 false 다
        };

        constexpr bool operator==( const DeclaredName& other ) const { return _id == other._id; }
        constexpr bool operator!=( const DeclaredName& other ) const { return _id != other._id; }
        /** @brief ID 오름차순입니다(정렬 · 찾기용, 사람이 보는 순서가 아니다). */
        constexpr bool operator<( const DeclaredName& other ) const { return _id < other._id; }

        constexpr bool isValid() const { return _id != 0; }
        /** @brief 빈 이름이면 true 입니다. id 칸의 형식이 이름 형식이든 글이든 같은 판정을 쓰는 쪽(`GameCatalog::tryAdd`)이 부른다. */
        constexpr bool empty() const { return _id == 0; }
        /** @brief 이름 해시입니다(대소문자 무시, 빈 이름은 0). 해시 표의 키로 쓴다. */
        constexpr uint64 getID() const { return _id; }
        /** @brief 해시 컨테이너의 키 해시입니다(`DefaultHash`). 이름 해시 그대로다. */
        constexpr uint64 computeHash() const { return _id; }
        /** @brief 오류 글에 싣는 철자입니다. 빈 이름이면 빈 글이다(`getString` 은 nullptr). */
        constexpr const utf8* c_str() const { return _pString != nullptr ? _pString : ""; }
        /** @brief 표가 든 철자입니다. 빈 이름이면 nullptr 입니다. */
        constexpr const utf8* getString() const { return _pString; }

    private:
        friend TName; ///< 바탕은 이름 형식 @p TName 만 짓는다(다른 형식이 같은 인자로 상속하는 실수는 컴파일 오류다)

        constexpr DeclaredName() = default;
        constexpr DeclaredName( uint64 id, const utf8* pString )
            : _id{ id }
            , _pString{ pString }
        {
        }

    private:
        // 칸이 공개면 표를 거치지 않고 아무 해시 · 글자로 값을 지을 수 있다. 값은 파생 형식의 생성자(표만 부른다)로만 생긴다.
        uint64      _id{ 0 };            ///< 이름 해시(대소문자 무시). 0 이면 빈 이름
        const utf8* _pString{ nullptr }; ///< 표가 든 철자(이름 풀의 글자, 프로세스가 끝날 때까지 산다)
    };
} // namespace sw
