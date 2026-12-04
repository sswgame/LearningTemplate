/**
 * @file ShopViewModel.h
 * @brief 상점 문서가 `{bind:_balance}` · `{bind:_status}` 로 읽는 값입니다.
 */
#pragma once
#include "Core/Container/string.h"

#include "Engine/Presentation/UIViewModel.h"

#include "Game/Framework/GameFrameworkExports.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class ShopViewModel @brief 상점 문서가 `{bind:_balance}` · `{bind:_status}` 로 읽는 값입니다. */
    REFLECT()
    class SW_GAME_API ShopViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY();

        ShopViewModel();
        ~ShopViewModel() override;

        const TypeInfo* getTypeInfo() const override;
        void            setBalance( const string& text ) { (void)SW_SET_VIEW_MODEL_FIELD( _balance, text ); }
        void            setStatus( const string& text ) { (void)SW_SET_VIEW_MODEL_FIELD( _status, text ); }

    private:
        PROPERTY( DisplayName = "Balance" )
        string _balance{};
        PROPERTY( DisplayName = "Status" )
        string _status{};
    };
} // namespace sw
