#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/GoodsDisplayComponent.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    namespace
    {
        struct GoodsDisplayComponentInternal
        {
            /** @brief `<id>_<번호>` 의 id 입니다. 자리 이름이 아니면 빈 이름입니다. */
            static hashed_string parseSlotItem( const string& name )
            {
                const size_t split    = name.rfind( '_' );
                const bool   bHasStem = split != string::npos && split > 0;
                if ( bHasStem == false || split + 1 >= name.size() )
                    return hashed_string{};
                for ( size_t index = split + 1; index < name.size(); ++index )
                {
                    const bool bDigit = '0' <= name[index] && name[index] <= '9';
                    if ( bDigit == false )
                        return hashed_string{};
                }
                return hashed_string( name.substr( 0, split ) );
            }
        };
    } // namespace

    GoodsDisplayComponent::GoodsDisplayComponent( GameObject& owner )
        : Component{ owner }
        , _items{}
    {
        setCanEverTick( false );
    }

    void GoodsDisplayComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        apply();
    }

    void GoodsDisplayComponent::setItems( const ItemStackList& items )
    {
        _items = items;
        apply();
    }

    int32 GoodsDisplayComponent::countShown( const hashed_string& itemID ) const
    {
        int32 count = 0;
        getOwner().forEachComponentOfType<MeshComponent>( [&itemID, &count]( const MeshComponent* pMesh )
        {
            const bool bSlot = GoodsDisplayComponentInternal::parseSlotItem( string( pMesh->getComponentName().c_str() ) ) == itemID;
            if ( bSlot && pMesh->isVisible() )
                ++count;
        } );
        return count;
    }

    void GoodsDisplayComponent::computeShown( const ItemStackList& items, const vector<string>& listName, vector<int8>& outListShown )
    {
        outListShown.clear();
        ItemStackList used; // 앞 자리에 이미 쓴 수
        for ( const string& name : listName )
        {
            const hashed_string itemID = GoodsDisplayComponentInternal::parseSlotItem( name );
            if ( itemID.empty() )
            {
                outListShown.push_back( kNotSlot );
                continue;
            }
            const bool bShown = used.getItemCount( itemID ) < items.getItemCount( itemID );
            if ( bShown )
                used.addItem( itemID, 1 );
            outListShown.push_back( bShown ? 1 : 0 );
        }
    }

    void GoodsDisplayComponent::apply()
    {
        vector<MeshComponent*> listMesh;
        vector<string>         listName;
        getOwner().forEachComponentOfType<MeshComponent>( [&listMesh, &listName]( MeshComponent* pMesh )
        {
            listMesh.push_back( pMesh );
            listName.push_back( string( pMesh->getComponentName().c_str() ) );
        } );
        vector<int8> listShown;
        computeShown( _items, listName, listShown );
        for ( size_t index = 0; index < listMesh.size(); ++index )
        {
            if ( listShown[index] != kNotSlot )
                listMesh[index]->setVisible( listShown[index] == 1 );
        }
    }
} // namespace sw
