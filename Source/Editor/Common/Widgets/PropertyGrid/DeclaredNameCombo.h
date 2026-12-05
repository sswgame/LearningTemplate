/**
 * @file DeclaredNameCombo.h
 * @brief 선언된 이름(`TagID` · `FlagName`)을 그 선언 표에서 검색해 고르는 콤보입니다(언리얼 GameplayTag 선택기 자리).
 * @details 속성 창의 칸(`DeclaredNamePropertyDrawer`)과 CallInEditor 인자 입력란이 같은 콤보를 쓴다. 고르는 목록이 곧 표라서 선언되지 않은 이름은 들어가지 않는다.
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
        vector<TName>                          _listName{};                                 ///< 연 콤보의 선언된 이름(이름순)
        fixed_string<constant::buffer::kMax64> _search{};                                   ///< 연 콤보의 검색 글
        uint32                                 _openID{ constant::invalid_index::kUint32 }; ///< 열린 콤보의 ImGui ID
    };
} // namespace sw::editor
