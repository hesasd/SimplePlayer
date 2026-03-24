#pragma once
#include <atomic>
#include <memory>

template<typename T>
class MPMCQueue {
private:
    struct Node {
        std::atomic<Node*> next;
        std::atomic<T*> data;

        Node() : next(nullptr), data(nullptr) {}
    };

    std::atomic<Node*> head_;
    std::atomic<Node*> tail_;
    std::atomic<size_t> size_{ 0 };

public:
    MPMCQueue() {
        Node* node = new Node();
        head_.store(node);
        tail_.store(node);
    }

    ~MPMCQueue() {
        // Free all real nodes (skip dummy)
        while (true) {
            Node* head = head_.load();
            Node* next = head->next.load(std::memory_order_relaxed);
            if (!head->data.load() && !next) {
                // dummy node with no data, no next - delete it and done
                delete head;
                break;
            }
            if (!head_.compare_exchange_weak(head, next,
                    std::memory_order_seq_cst, std::memory_order_relaxed))
                continue;
            if (head->data.load()) {
                delete head->data.load();
            }
            delete head;
        }
    }

    bool push(T value) {
        auto* new_node = new Node();
        new_node->data.store(new T(std::move(value)));

        while (true) {
            Node* tail = tail_.load();
            Node* next = tail->next.load();

            if (tail == tail_.load()) {
                if (next == nullptr) {
                    if (tail->next.compare_exchange_weak(next, new_node)) {
                        tail_.compare_exchange_weak(tail, new_node);
                        size_.fetch_add(1);
                        return true;
                    }
                } else {
                    tail_.compare_exchange_weak(tail, next);
                }
            }
        }
    }

    bool Pop(T& value) {
        while (true) {
            Node* head = head_.load();
            Node* tail = tail_.load();
            Node* next = head->next.load();

            if (head == head_.load()) {
                if (head == tail) {
                    if (next == nullptr) {
                        return false;
                    }
                    tail_.compare_exchange_weak(tail, next);
                } else {
                    T* data = next->data.load();
                    if (data && next->data.compare_exchange_weak(data, nullptr)) {
                        value = std::move(*data);
                        delete data;

                        if (head_.compare_exchange_weak(head, next)) {
                            delete head;
                            size_.fetch_sub(1);
                            return true;
                        }
                    }
                }
            }
        }
    }

    size_t size() const {
        return size_.load();
    }
};
