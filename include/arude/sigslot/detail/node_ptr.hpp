///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include <concepts>
#include <utility>

namespace arude::sigslot::detail
{

// The static analyser cannot see a node's reference count, so it takes any
// release_ref() for the last one and reports every later use of the node as a
// use after free. Sanitizer runs are what hold the counting correct.
// NOLINTBEGIN(clang-analyzer-cplusplus.NewDelete)

///
/// One counted reference to a node.
/// The node counts its own references, through add_ref() and release_ref(), so
/// this is an intrusive pointer: copying takes another reference and
/// destruction releases one. A null node_ptr holds none.
///
/// \tparam T The node type: anything with add_ref() and release_ref().
///
template<typename T>
class node_ptr final
{
public: // Structors
  ///
  /// Default ctor, holding no node.
  ///
  node_ptr() = default;

  ///
  /// Ctor taking a reference to the node given.
  /// \param node The node, or nullptr for none.
  ///
  explicit node_ptr(T* node) noexcept;

  ///
  /// Converting ctor, taking another reference to the same node as a base.
  /// \tparam U The other node type, which must convert to T.
  /// \param other The node_ptr to copy.
  ///
  template<typename U>
    requires std::convertible_to<U*, T*>
  explicit node_ptr(const node_ptr<U>& other) noexcept;

  ///
  /// Copy ctor, taking another reference.
  /// \param other The node_ptr to copy.
  ///
  node_ptr(const node_ptr& other) noexcept;

  ///
  /// Move ctor, taking over the reference and leaving other null.
  /// \param other The node_ptr to move from.
  ///
  node_ptr(node_ptr&& other) noexcept;

  ///
  /// Dtor, releasing the reference held.
  ///
  ~node_ptr();

public: // Operators
  ///
  /// Copy operator, safe against self-assignment.
  /// \param other The node_ptr to copy.
  /// \return This node_ptr.
  ///
  auto operator=(const node_ptr& other) noexcept -> node_ptr&;

  ///
  /// Move operator, safe against self-assignment.
  /// \param other The node_ptr to move from, left null.
  /// \return This node_ptr.
  ///
  auto operator=(node_ptr&& other) noexcept -> node_ptr&;

  ///
  /// \return The node, which must not be null.
  ///
  auto operator->() const noexcept -> T*;

  ///
  /// \return Whether a node is held.
  ///
  explicit operator bool() const noexcept;

  ///
  /// Two node_ptr are equal when they refer to the same node.
  /// \return Whether they do.
  ///
  auto operator==(const node_ptr&) const noexcept -> bool = default;

public: // Methods
  ///
  /// \return The node, or nullptr.
  ///
  [[nodiscard]] auto get() const noexcept -> T*;

  ///
  /// Releases the reference held and holds none.
  ///
  auto reset() noexcept -> void;

private: // Variables
  T* node_ = nullptr;
};

///
///
template<typename T>
node_ptr<T>::node_ptr(T* const node) noexcept
  : node_{node}
{
  if(node_ != nullptr)
  {
    node_->add_ref();
  }
}

///
///
template<typename T>
template<typename U>
  requires std::convertible_to<U*, T*>
node_ptr<T>::node_ptr(const node_ptr<U>& other) noexcept
  : node_ptr{static_cast<T*>(other.get())}
{
}

///
///
template<typename T>
node_ptr<T>::node_ptr(const node_ptr& other) noexcept
  : node_ptr{other.node_}
{
}

///
///
template<typename T>
node_ptr<T>::node_ptr(node_ptr&& other) noexcept
  : node_{std::exchange(other.node_, nullptr)}
{
}

///
///
template<typename T>
node_ptr<T>::~node_ptr()
{
  reset();
}

///
///
template<typename T>
auto node_ptr<T>::operator=(const node_ptr& other) noexcept -> node_ptr&
{
  if(this != &other)
  {
    auto copy = other;
    std::swap(node_, copy.node_);
  }
  return *this;
}

///
///
template<typename T>
auto node_ptr<T>::operator=(node_ptr&& other) noexcept -> node_ptr&
{
  if(this != &other)
  {
    auto moved = std::move(other);
    std::swap(node_, moved.node_);
  }
  return *this;
}

///
///
template<typename T>
auto node_ptr<T>::operator->() const noexcept -> T*
{
  return node_;
}

///
///
template<typename T>
node_ptr<T>::operator bool() const noexcept
{
  return node_ != nullptr;
}

///
///
template<typename T>
auto node_ptr<T>::get() const noexcept -> T*
{
  return node_;
}

///
///
template<typename T>
auto node_ptr<T>::reset() noexcept -> void
{
  if(auto* const node = std::exchange(node_, nullptr); node != nullptr)
  {
    node->release_ref();
  }
}

// NOLINTEND(clang-analyzer-cplusplus.NewDelete)

} // namespace arude::sigslot::detail
