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

    void GoodsDisplayComponent::computeShown( const ItemStackList& items, const vector<string>& names, vector<int8>& outShownList )
    {
        outShownList.clear();
        ItemStackList used; // 앞 자리에 이미 쓴 수
        for ( const string& name : names )
        {
            const hashed_string itemID = GoodsDisplayComponentInternal::parseSlotItem( name );
            if ( itemID.empty() )
            {
                outShownList.push_back( kNotSlot );
                continue;
            }
            const bool bShown = used.getItemCount( itemID ) < items.getItemCount( itemID );
            if ( bShown )
                used.addItem( itemID, 1 );
            outShownList.push_back( bShown ? 1 : 0 );
        }
    }

    void GoodsDisplayComponent::apply()
    {
        vector<MeshComponent*> meshes;
        vector<string>         names;
        getOwner().forEachComponentOfType<MeshComponent>( [&meshes, &names]( MeshComponent* pMesh )
        {
            meshes.push_back( pMesh );
            names.push_back( string( pMesh->getComponentName().c_str() ) );
        } );
        vector<int8> shownList;
        computeShown( _items, names, shownList );
        for ( size_t index = 0; index < meshes.size(); ++index )
        {
            if ( shownList[index] != kNotSlot )
                meshes[index]->setVisible( shownList[index] == 1 );
        }
    }
} // namespace sw
