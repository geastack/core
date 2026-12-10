// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace gea::embedded::ui {

namespace detail {

// One subscriber: a plain function pointer and the context it runs with, not a
// `std::function` -- 12 bytes on a 32-bit target instead of 16-20, and no
// type-erasure allocation hiding inside each entry. `drop` is null when the
// caller owns the context; otherwise it frees the heap copy the cell made.
struct Subscriber {
  using Invoke = void (*)(void *);
  using Drop = void (*)(void *);
  Invoke invoke;
  void *context;
  Drop drop_;

  template <typename F>
  static Subscriber owning(F &&effect) {
    using Effect = std::decay_t<F>;
    return Subscriber{&invokeOwned<Effect>, new Effect(std::forward<F>(effect)), &dropOwned<Effect>};
  }
  static std::size_t tokenOf(void *context) { return reinterpret_cast<std::uintptr_t>(context); }

  void run() const { invoke(context); }
  void drop() const {
    if (drop_) drop_(context);
  }
  std::size_t token() const { return tokenOf(context); }

private:
  template <typename Effect>
  static void invokeOwned(void *context) {
    (*static_cast<Effect *>(context))();
  }
  template <typename Effect>
  static void dropOwned(void *context) {
    delete static_cast<Effect *>(context);
  }
};

// The subscriber list every reactive cell carries.
//
// A caller that already owns the state its effect needs passes it as the
// context and keeps it alive itself (`subscribe(invoke, context)`); any other
// callable is moved to the heap once and owned here (`subscribe(effect)`),
// released on unsubscribe or when the cell goes away.
//
// Copying a cell copies no subscribers: a copy is a new cell, and the effects
// registered on the original write to the original's nodes. (Copying them was
// also never sound -- two cells would each run, and later release, the same
// effect.) Moving a cell moves its subscribers.
class SignalSubscribers {
public:
  using Invoke = Subscriber::Invoke;

  SignalSubscribers() = default;
  SignalSubscribers(const SignalSubscribers &) noexcept {}
  SignalSubscribers &operator=(const SignalSubscribers &) noexcept { return *this; }
  SignalSubscribers(SignalSubscribers &&other) noexcept : entries_(std::move(other.entries_)) { other.entries_.clear(); }
  SignalSubscribers &operator=(SignalSubscribers &&other) noexcept {
    if (this != &other) {
      release();
      entries_ = std::move(other.entries_);
      other.entries_.clear();
    }
    return *this;
  }
  ~SignalSubscribers() { release(); }

  // Register an effect whose context the caller owns and keeps alive until it
  // unsubscribes. Returns a token for `unsubscribe(token)`.
  std::size_t subscribe(Invoke invoke, void *context) const {
    entries_.push_back(Subscriber{invoke, context, nullptr});
    return Subscriber::tokenOf(context);
  }

  // Register any callable; the cell owns a heap copy of it.
  //
  // Returns a token, so an effect whose node is gone can be released. A
  // renderer that rebuilds a list re-subscribes the SAME element cells (they
  // live in the store and survive the rebuild), so without a release the
  // subscriber list grows without bound AND the previous generation's effects
  // keep writing to node ids the tree has since recycled -- a silent
  // cross-wire, not a crash. Callers that ignore the token are unaffected.
  template <typename F>
  std::size_t subscribe(F &&effect) const {
    entries_.push_back(Subscriber::owning(std::forward<F>(effect)));
    return entries_.back().token();
  }

  void unsubscribe(std::size_t token) const {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
      if (entries_[i].token() == token) {
        erase(i);
        return;
      }
    }
  }

  void unsubscribe(Invoke invoke, void *context) const {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
      if (entries_[i].invoke == invoke && entries_[i].context == context) {
        erase(i);
        return;
      }
    }
  }

  void notify() const {
    // Index-based and size-rechecked: an effect may subscribe or release
    // entries while it runs.
    for (std::size_t i = 0; i < entries_.size(); ++i) entries_[i].run();
  }

private:
  void erase(std::size_t i) const {
    const Subscriber gone = entries_[i];
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
    gone.drop();
  }

  void release() const {
    auto entries = std::move(entries_);
    entries_.clear();
    for (const Subscriber &entry : entries) entry.drop();
  }

  // `mutable` so `notify()` and `subscribe()` stay `const` and so the
  // auto-emitted (and neutralized) `__gea_to_value() const` never forces a
  // non-const path.
  mutable std::vector<Subscriber> entries_;
};

// Subscribers that asked to run once per frame rather than once per write.
//
// A view binding only re-reads its cell and writes a node, so running it on
// every write of a field written N times in one handler does the node write N
// times and keeps only the last. A deferred subscriber is queued on its first
// notification and runs once, at the frame's flush, against the final value.
//
// `inline` gives the queue one instance across every translation unit -- the
// program's generated units and the engine's frame loop share it.
//
// The compiler's runtime defers its view bindings when this is defined
// (gea_runtime.h's GEA_DEFERRED_VIEW_BINDINGS), so every frame loop that
// renders a program must call flushDeferredSubscribers() before the style pass,
// or bound nodes stop updating. Application::frame does; a target with its own
// loop does it too.
#define GEA_UI_DEFERRED_SUBSCRIBERS 1
struct DeferredRun {
  Subscriber::Invoke invoke;
  void *context;
};

inline std::vector<DeferredRun> &deferredRuns() {
  static std::vector<DeferredRun> runs;
  return runs;
}

struct DeferredFlushStats {
  std::uint32_t runs = 0;
  std::uint32_t flushes = 0;
};

inline DeferredFlushStats &deferredFlushStats() {
  static DeferredFlushStats stats;
  return stats;
}

inline void deferRun(Subscriber::Invoke invoke, void *context) { deferredRuns().push_back(DeferredRun{invoke, context}); }

// A context released while still queued: its slot is blanked, not erased, so a
// flush walking the queue keeps its indices.
inline void cancelDeferred(void *context) {
  for (DeferredRun &run : deferredRuns())
    if (run.context == context) run.invoke = nullptr;
}

}  // namespace detail

/**
 * Run every deferred subscriber queued since the last flush.
 *
 * A run may write another cell and queue more; those run in the same flush, so
 * the frame renders a settled tree. The queue is swapped out before running so
 * a run that queues does not reallocate the vector being walked.
 */
inline std::uint32_t flushDeferredSubscribers() {
  auto &queue = detail::deferredRuns();
  if (queue.empty()) return 0;
  std::uint32_t ran = 0;
  std::vector<detail::DeferredRun> batch;
  for (int round = 0; round < 64 && !queue.empty(); ++round) {
    batch.swap(queue);
    for (const detail::DeferredRun &run : batch)
      if (run.invoke) run.invoke(run.context);
    ran += static_cast<std::uint32_t>(batch.size());
    batch.clear();
  }
  auto &stats = detail::deferredFlushStats();
  stats.runs += ran;
  ++stats.flushes;
  return ran;
}

// Typed per-store notification registry for the embedded reactive renderer.
//
// Regular (CompiledStore-based) stores carry one SignalHub member; the store's
// write paths (re-lowered method dirty-flush + the dynamic proxy `set` trap)
// call `notify(field)`, and statically-dep'd renderer bindings register their
// scheduling thunk via `subscribe(field, effect)`. This replaces the dynamic
// `_priv` state-record → `direct` map → `gea_cpp_value` handler-list chain for
// those bindings: no record lookups, no boxed handler values — a flat typed
// vector with string keys (codegen literals on the subscribe side).
//
// Subscribers are a function pointer and a context, exactly as on `Signal`
// (see `detail::Subscriber`), each beside the field it listens to.
class SignalHub {
public:
  SignalHub() = default;
  SignalHub(const SignalHub &) noexcept {}
  SignalHub &operator=(const SignalHub &) noexcept { return *this; }
  SignalHub(SignalHub &&other) noexcept : entries_(std::move(other.entries_)) { other.entries_.clear(); }
  SignalHub &operator=(SignalHub &&other) noexcept {
    if (this != &other) {
      release();
      entries_ = std::move(other.entries_);
      other.entries_.clear();
    }
    return *this;
  }
  ~SignalHub() { release(); }

  // An effect whose context the caller owns and keeps alive until it
  // unsubscribes.
  std::size_t subscribe(const char *field, detail::Subscriber::Invoke invoke, void *context) {
    entries_.push_back(Entry{field, detail::Subscriber{invoke, context, nullptr}});
    return detail::Subscriber::tokenOf(context);
  }

  // Any callable; the hub owns a heap copy of it.
  template <typename F>
  std::size_t subscribe(const char *field, F &&effect) {
    entries_.push_back(Entry{field, detail::Subscriber::owning(std::forward<F>(effect))});
    return entries_.back().subscriber.token();
  }

  void unsubscribe(std::size_t id) {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
      if (entries_[i].subscriber.token() == id) {
        const detail::Subscriber gone = entries_[i].subscriber;
        entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
        gone.drop();
        return;
      }
    }
  }

  void notify(const char *field) const {
    // Index-based: an effect may subscribe more entries while running.
    for (std::size_t i = 0; i < entries_.size(); ++i) {
      if (std::strcmp(entries_[i].field.c_str(), field) == 0) entries_[i].subscriber.run();
    }
  }

  void notify(const std::string &field) const { notify(field.c_str()); }

private:
  struct Entry {
    std::string field;
    detail::Subscriber subscriber;
  };

  void release() {
    auto entries = std::move(entries_);
    entries_.clear();
    for (const Entry &entry : entries) entry.subscriber.drop();
  }

  std::vector<Entry> entries_;
};


// Typed reactive cell for the lean `ReactiveComponent` (component-as-store).
//
// A `ReactiveComponent`'s reactive fields compile to `Signal<T>` members on the
// generated instance. Reads convert to `const T&` (so `this->count + 1`,
// `gea_cpp_to_string(this->count)`, `static_cast<double>(this->count)` all work
// unchanged), and writes (`this->count = x`) assign and notify ONLY this field's
// subscribers. The mounted renderer subscribes a typed effect per node that
// reads the field, so a write re-runs exactly the effects that depend on it.
//
// Fully typed: no `gea_cpp_value`, no string-keyed observe, no Proxy. This is the
// lean counterpart to `CompiledStore`'s dynamic per-property observer map.
template <typename T>
class Signal : public detail::SignalSubscribers {
public:
  Signal() = default;
  Signal(T value) : value_(std::move(value)) {}  // NOLINT(google-explicit-constructor)

  // Read. Implicit so a `Signal<T>` is a drop-in for a `T` everywhere the
  // generated code reads the field (arithmetic, stringify, casts, comparisons).
  operator const T &() const { return value_; }  // NOLINT(google-explicit-constructor)
  const T &get() const { return value_; }

  // Write + notify. Unchanged-value writes are skipped so a no-op assignment
  // (or a write that recomputes the same value) does not re-render.
  Signal &operator=(const T &next) {
    if (value_ == next) return *this;
    value_ = next;
    notify();
    return *this;
  }
  Signal &operator=(T &&next) {
    if (value_ == next) return *this;
    value_ = std::move(next);
    notify();
    return *this;
  }

  // Comparisons against the underlying value. Needed explicitly for class types:
  // e.g. std::string's operator== is a TEMPLATE, and template argument deduction
  // does not consider Signal's implicit conversion, so `signal == std::string`
  // finds no candidate without these. (Arithmetic types ride the implicit
  // conversion to built-in operators and don't strictly need them.)
  friend bool operator==(const Signal &lhs, const T &rhs) { return lhs.value_ == rhs; }
  friend bool operator==(const T &lhs, const Signal &rhs) { return lhs == rhs.value_; }
  friend bool operator!=(const Signal &lhs, const T &rhs) { return !(lhs.value_ == rhs); }
  friend bool operator!=(const T &lhs, const Signal &rhs) { return !(lhs == rhs.value_); }

private:
  T value_{};
};

// A cell with no value: a revision. An array a renderer maps over cannot be a
// cell itself, so it gets a companion `<field>__rev` that every mutation
// notifies and the list subscribes to. Nothing ever reads a revision, so it
// carries only its subscribers.
template <>
class Signal<void> : public detail::SignalSubscribers {};

}  // namespace gea::embedded::ui
