#include "pch.h"

#include "Engine/UI/Screen/UIModelScreen.h"

namespace sw
{
    namespace
    {
        struct UIModelScreenInternal
        {
            static constexpr const utf8* kCloseCommand   = "Close";
            static constexpr const utf8* kRefreshCommand = "Refresh";
        };
    } // namespace

    UIModelScreen::UIModelScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _shownRevision{ 0 }
        , _bBuilt{ SW_FALSE }
        , _viewModel{}
    {
        setViewModel( &_viewModel );
    }

    UIModelScreen::~UIModelScreen()
    {
        setViewModel( nullptr );
    }

    const TypeInfo* UIModelScreen::getTypeInfo() const
    {
        return StaticType();
    }

    bool UIModelScreen::onCommand( const hashed_string& command, Widget& source )
    {
        using Internal = UIModelScreenInternal;
        if ( command == hashed_string( Internal::kCloseCommand ) )
        {
            close();
            return true;
        }
        if ( command == hashed_string( Internal::kRefreshCommand ) && refreshModel() )
            return true;
        return UIScreen::onCommand( command, source );
    }

    void UIModelScreen::onTick( float32 deltaSeconds )
    {
        UIScreen::onTick( deltaSeconds );
        if ( findModelRevision().has_value() == false )
        {
            close(); // 모델을 소유한 쪽(게임 인스턴스)이 먼저 내려갔다 — 화면도 함께 닫는다
            return;
        }
        updateModel();
        const optional<uint64> revision = findModelRevision();
        if ( revision.has_value() == false )
            return;
        if ( _bBuilt == false || *revision != _shownRevision )
            rebuild();
    }

    void UIModelScreen::markShown( uint64 revision )
    {
        _shownRevision = revision;
        _bBuilt        = SW_TRUE;
    }
} // namespace sw
