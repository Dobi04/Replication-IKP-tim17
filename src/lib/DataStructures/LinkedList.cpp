#include "LinkedList.h"
#include <new>

LinkedList::LinkedList()
{
    head = nullptr;
    tail = nullptr;
    size = 0;
}

LinkedList::~LinkedList()
{
    Clear();
}

bool LinkedList::Append(void* data)
{
    LinkedListNode* newNode = new (std::nothrow) LinkedListNode;

    if (newNode == nullptr)
        return false;

    newNode->data = data;
    newNode->next = nullptr;

    if (head == nullptr)
        head = newNode;
    else
        tail->next = newNode;

    tail = newNode;
    size++;

    return true;
}

bool LinkedList::Remove(void* data)
{
    LinkedListNode* current = head;
    LinkedListNode* previous = nullptr;

    while (current != nullptr)
    {
        if (current->data == data)
        {
            if (previous == nullptr)
                head = current->next;
            else
                previous->next = current->next;

            if (current == tail)
                tail = previous;

            delete current;
            size--;

            return true;
        }

        previous = current;
        current = current->next;
    }

    return false;
}

void* LinkedList::PopFront()
{
    if (head == nullptr)
        return nullptr;

    LinkedListNode* first = head;
    void* data = first->data;

    head = first->next;

    if (head == nullptr)
        tail = nullptr;

    delete first;
    size--;

    return data;
}

void* LinkedList::PeekFront() const
{
    if (head == nullptr)
        return nullptr;

    return head->data;
}

uint32_t LinkedList::Size() const
{
    return size;
}

bool LinkedList::IsEmpty() const
{
    return size == 0;
}

void LinkedList::Clear()
{
    LinkedListNode* current = head;

    while (current != nullptr)
    {
        LinkedListNode* next = current->next;
        delete current;
        current = next;
    }

    head = nullptr;
    tail = nullptr;
    size = 0;
}
