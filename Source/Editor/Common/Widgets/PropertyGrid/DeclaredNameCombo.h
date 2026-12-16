/**
 * @file DeclaredNameCombo.h
 * @brief 선언된 이름(`TagID` · `FlagName`)을 그 선언 표에서 검색해 고르는 콤보입니다(언리얼 GameplayTag 선택기 자리).
 * @details 속성 창의 칸(`DeclaredNamePropertyDrawer`)과 CallInEditor 인자 입력란이 같은 콤보를 쓴다. 고르는 목록이 곧 표라서 선언되지 않은 이름은 들어가지 않는다.
 *          태그는 `TagRegistry` 의 부모 링크로 접고 펴는 나무로 보이고(언리얼 GameplayTag 선택기), 검색 글이 있으면 맞는 전체 이름의 목록이다. 플래그 표는 계층이 없어 늘 목록이다.
 *          정의는 `DeclaredNamePropertyDrawer.cpp` 에 있고 `TagID` · `FlagName` 두 형식만 명시적으로 인스턴스화한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/fixed_string.h"

namespace sw::editor
{
    /**
     * @class DeclaredNameCombo
     * @brief 선언 표 `TName::Registry` 의 이름을 콤보에서 고릅니다. 목록은 콤보를 연 프레임에 한 번 모은다(열려 있는 동안 표가 바뀌지 않는다).
     * @details ImGui 는 콤보를 한 번에 하나만 열므로 형식마다 객체 하나가 여러 칸을 그려도 된다. 연 칸은 ImGui ID 로 기억해 칸이 바뀌면 목록을 다시 모은다.
     */
    template <typename TName>
    class DeclaredNameCombo
    {
    public:
        /**
         * @brief 콤보 @p pID 를 그립니다. 지금 값의 철자는 @p current(빈 글이면 없음)입니다.
         * @return 다른 이름을 고른 프레임에만 true 이고 @p outPicked 에 그 이름(없음을 고르면 빈 이름)을 담습니다.
         */
        bool draw( const utf8* pID, string_view current, TName& outPicked );

    private:
        /** @brief 나무의 한 줄입니다. 줄은 부모 뒤에 자식이 오는 깊이 우선 차례다. */
        struct TreeRow
        {
            TName  _name{};
            uint32 _depth{ 0 };
            uint32 _leafOffset{ 0 }; ///< 전체 이름(`Ammo.Arrow`)에서 마지막 마디(`Arrow`)가 시작하는 자리
            bool   _bHasChildren{ false };
        };

        /** @brief `_listName` 을 표의 부모 링크로 깊이 우선 줄 세워 `_listTreeRow` 를 채웁니다. 계층 표(`TagID`)만 채우고 다른 표는 비운다. */
        void collectTree();
        /** @brief `_listTreeRow` 를 접고 펴는 나무로 그립니다. @p bRevealCurrent 면 지금 값 @p current 의 조상을 편다. 다른 이름을 고른 프레임에만 true 입니다. */
        bool drawTree( string_view current, bool bRevealCurrent, TName& outPicked );

    private:
        vector<TName>                          _listName{};                                 ///< 연 콤보의 선언된 이름(이름순)
        vector<TreeRow>                        _listTreeRow{};                              ///< 연 콤보의 나무 줄(계층 표만)
        vector<uint32>                         _listShownIndex{};                           ///< 목록으로 보일 때 검색에 맞는 `_listName` 자리(보이는 줄만 그린다)
        fixed_string<constant::buffer::kMax64> _search{};                                   ///< 연 콤보의 검색 글
        uint32                                 _openID{ constant::invalid_index::kUint32 }; ///< 열린 콤보의 ImGui ID
    };
} // namespace sw::editor
