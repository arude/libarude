///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The module interface. A facade over the headers rather than a second
/// implementation: they stay canonical and are not aware this file exists.
///
/// The headers are included in the global module fragment, so every entity
/// keeps global-module linkage and is the same entity a header consumer sees.
/// Attaching them to the module instead — by compiling the headers in the
/// purview behind an export macro — would give a module consumer and a header
/// consumer two distinct arude::exception types. Nothing would fail to compile
/// or link; a throw from one would simply walk past catch(const exception_base&)
/// in the other. For an exception library that is the wrong trade at any price.
/// test/module/ links both consumption styles into one program to hold that.
///
/// The configuration support is carried under the same guard the headers use.
/// ARUDE_NO_CONFIG is a PUBLIC compile definition of the library target, so it
/// arrives here from the build that decided it, and the module offers what the
/// build has: with the support declined, reflect-cpp was never fetched, the
/// header cannot compile, and there are no names to export.
///
/// The SQLite wrapper is carried the same way, under the guard that goes the
/// other way round because the wrapper is opt-in: ARUDE_ENABLE_SQLITE is
/// defined only by a build that asked for it.
///
/// Scripting is carried under ARUDE_NO_SCRIPT, as the configuration support
/// is under its guard. Lua itself is compiled into libarude and appears in no
/// header, so nothing of it reaches the fragment.
///
/// The execution support in arude/exec.hpp, and arude::fs::watch, which is
/// built on it, are carried too. They were left out while including stdexec
/// in this fragment crashed clang while it generated code for the module, in
/// stdexec::__var::__visit_alt. With stdexec pinned to v0.11.0, clang 21 and
/// 23 both build it, and test/module/ runs work on a pool, a strand and a
/// watch through the import. stdexec's own names are not re-exported: a
/// module consumer that writes stdexec::sync_wait includes stdexec beside the
/// import, which the fragment makes the same entity a header consumer sees.
///

module;

// Everything the headers need has to be included here. An include in the
// purview would re-declare all of std as module-attached.
#include "arude/enum.hpp"
#include "arude/exception.hpp"
#include "arude/exception_report.hpp"
#include "arude/exec.hpp"
#include "arude/fs/change.hpp"
#include "arude/fs/entry.hpp"
#include "arude/fs/listing.hpp"
#include "arude/fs/scan_root.hpp"
#include "arude/fs/watch.hpp"
#include "arude/function_signature.hpp"
#include "arude/hello_world.hpp"
#include "arude/log.hpp"
#include "arude/log_config.hpp"
#include "arude/non_owning_t.hpp"
#include "arude/noncopyable.hpp"
#include "arude/pimpl_owner.hpp"
#include "arude/signal_owner.hpp"
#include "arude/sigslot.hpp"
#include "arude/type_key.hpp"
#include "arude/type_name.hpp"
#include "arude/type_traits.hpp"

// Out of the sorted group above because it is conditional, and guarded exactly
// as arude/arude.hpp guards it. This pulls reflect-cpp's headers into the
// fragment as well, which is what a module consumer of the configuration
// interface needs, since document::get() and set() reflect the consumer's
// section types in the consumer's own translation unit, and it costs a header
// consumer nothing.
#if !(defined ARUDE_NO_CONFIG)
  #include "arude/config.hpp"
#endif // #if !(defined ARUDE_NO_CONFIG)

// Conditional for the same reason, and guarded as arude/arude.hpp guards it.
#if (defined ARUDE_ENABLE_SQLITE)
  #include "arude/sqlite.hpp"
#endif // #if (defined ARUDE_ENABLE_SQLITE)

// Conditional for the same reason, and guarded as arude/arude.hpp guards it.
#if !(defined ARUDE_NO_SCRIPT)
  #include "arude/script.hpp"
#endif // #if !(defined ARUDE_NO_SCRIPT)

// The networking, guarded as arude/arude.hpp guards it. It brings
// Asio's headers into the fragment, which a module consumer of com_io's
// asynchronous operations needs, since they are templates instantiated in the
// consumer's own translation unit.
#if !(defined ARUDE_NO_NET)
  #include "arude/net.hpp"
#endif // #if !(defined ARUDE_NO_NET)

// Named directly by the bitwise operator re-exports below, rather than reached
// through arude/enum.hpp.
#include <magic_enum/magic_enum_bitwise.hpp>

export module arude;

namespace arude::detail
{

// Reachability anchors. A declaration in the global module fragment is
// discarded unless it is decl-reachable from an exported declaration, and a
// std::formatter specialization for a re-exported type is not: nothing in the
// export list below mentions it. Naming each one in an alias that is itself
// exported is what keeps it.
//
// This is not belt-and-braces. GCC prunes as the standard allows and clang
// keeps the whole fragment, so without these, formatting an arude::exception
// through the module compiles under clang and fails under GCC only. The
// specializations cannot simply be moved into the purview instead: the headers
// format std::source_location themselves, so they need it while they are being
// included, which is before the purview begins.
using source_location_formatter_t = std::formatter<std::source_location>;
using exception_base_formatter_t = std::formatter<arude::exception_base>;

} // namespace arude::detail

#if !(defined ARUDE_NO_CONFIG)

namespace arude::config::detail
{

// Reachability anchor, for the reason given above. It anchors one
// instantiation of the formatter arude/enum.hpp carries for every enum, which
// is the instantiation an exception report of the configuration support's
// errors needs. It cannot do more than that: what the fragment holds is a
// partial specialization, a using-declaration can only name an instantiation
// of one, and so a module consumer formatting an enum of its own is relying on
// that partial specialization surviving the prune rather than on anything here.
using config_errors_formatter_t = std::formatter<arude::config::config_error>;

} // namespace arude::config::detail

#endif // #if !(defined ARUDE_NO_CONFIG)

#if (defined ARUDE_ENABLE_SQLITE)

namespace arude::sqlite::detail
{

// Reachability anchor for the SQLite wrapper's errors, for the reason the
// configuration support's has one.
using sqlite_errors_formatter_t = std::formatter<arude::sqlite::sqlite_error>;

} // namespace arude::sqlite::detail

#endif // #if (defined ARUDE_ENABLE_SQLITE)

#if !(defined ARUDE_NO_SCRIPT)

namespace arude::script::detail
{

// Reachability anchor for the scripting errors, for the reason the
// configuration support's has one.
using script_errors_formatter_t = std::formatter<arude::script::script_error>;

} // namespace arude::script::detail

#endif // #if !(defined ARUDE_NO_SCRIPT)

///
/// The public interface, re-exported.
/// A using-declaration carries the whole overload set, so exception_report
/// needs one entry rather than one per overload. A public name added to a
/// header and not listed here is invisible to module consumers and to nobody
/// else, which is what test/module/test_module.cpp exists to catch.
///
export namespace arude
{

// The enum names are magic_enum's entities, re-exported a second time. They are
// attached to the global module like every other header entity here, so a
// module consumer and a header consumer share one enum_name and not two.
using ::arude::case_insensitive;
using ::arude::enum_c;
using ::arude::enum_cast;
using ::arude::enum_cast_throw;
using ::arude::enum_contains;
using ::arude::enum_count;
using ::arude::enum_entries;
using ::arude::enum_index;
using ::arude::enum_integer;
using ::arude::enum_name;
using ::arude::enum_names;
using ::arude::enum_type_name;
using ::arude::enum_value;
using ::arude::enum_values;

using ::arude::dependent_t;
using ::arude::exception;
using ::arude::exception_base;
using ::arude::exception_message;
using ::arude::exception_report;
using ::arude::exception_stacktrace_t;
using ::arude::exception_string_t;
using ::arude::exception_user_data_c;
using ::arude::function_signature;
using ::arude::hello_world;

// The logging functions only. The ARUDE_LOG macros are macros, so they do not
// come across a module boundary at all and a consumer that wants them has to
// include arude/log.hpp the usual way.
using ::arude::log;
using ::arude::log_config;
using ::arude::log_global_log_level;
using ::arude::log_level;
using ::arude::log_record;
using ::arude::log_session;

using ::arude::non_owning_t;
using ::arude::noncopyable;
using ::arude::pimpl_owner;
using ::arude::signal_owner;
using ::arude::signal_owner_base;
using ::arude::signal_relay;
using ::arude::stacktrace_available;
using ::arude::type_key;
using ::arude::type_key_t;
using ::arude::type_name;

} // namespace arude

///
/// The signals and slots, re-exported.
/// ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT is a PUBLIC compile definition of the
/// library, so the default thread policy exported here is the one the build
/// chose, and the same one a header consumer of that build sees.
///
export namespace arude::sigslot
{

using ::arude::sigslot::all_of;
using ::arude::sigslot::and_all;
using ::arude::sigslot::any_of;
using ::arude::sigslot::at_back;
using ::arude::sigslot::at_front;
using ::arude::sigslot::collector_c;
using ::arude::sigslot::connection;
using ::arude::sigslot::default_collector_policy_t;
using ::arude::sigslot::default_thread_policy_t;
using ::arude::sigslot::discard;
using ::arude::sigslot::group;
using ::arude::sigslot::last;
using ::arude::sigslot::multi_thread;
using ::arude::sigslot::or_all;
using ::arude::sigslot::placement;
using ::arude::sigslot::scoped_block;
using ::arude::sigslot::scoped_connection;
using ::arude::sigslot::sig;
using ::arude::sigslot::single_thread;
using ::arude::sigslot::sum;
using ::arude::sigslot::thread_policy_c;
using ::arude::sigslot::to_vector;
using ::arude::sigslot::void_result;

} // namespace arude::sigslot

// The bitwise operators for flag enumerations, re-exported the way
// arude/enum.hpp keeps them: a namespace of their own, brought in with a
// using-directive where flags are combined.
export namespace arude::bitwise_operators
{

using magic_enum::bitwise_operators::operator&;
using magic_enum::bitwise_operators::operator&=;
using magic_enum::bitwise_operators::operator^;
using magic_enum::bitwise_operators::operator^=;
using magic_enum::bitwise_operators::operator|;
using magic_enum::bitwise_operators::operator|=;
using magic_enum::bitwise_operators::operator~;

} // namespace arude::bitwise_operators

///
/// The execution support, re-exported.
///
export namespace arude::exec
{

using ::arude::exec::context;
using ::arude::exec::global_source;
using ::arude::exec::is_running;
using ::arude::exec::joining_scope;
using ::arude::exec::pool_domain;
using ::arude::exec::pool_env;
using ::arude::exec::pool_scheduler;
using ::arude::exec::pool_sender;
using ::arude::exec::priority;
using ::arude::exec::scheduler;
using ::arude::exec::scheduler_source_c;
using ::arude::exec::scope_owner;
using ::arude::exec::scope_token;
using ::arude::exec::shutdown;
using ::arude::exec::shutdown_kind;
using ::arude::exec::source_ref;
using ::arude::exec::start;
using ::arude::exec::strand;
using ::arude::exec::strand_env;
using ::arude::exec::strand_scheduler;
using ::arude::exec::strand_sender;
using ::arude::exec::strand_source;
using ::arude::exec::thread_pool;

} // namespace arude::exec

///
/// The filesystem support, re-exported.
///
export namespace arude::fs
{

using ::arude::fs::change;
using ::arude::fs::change_kind;
using ::arude::fs::diff;
using ::arude::fs::entry;
using ::arude::fs::entry_type;
using ::arude::fs::file_id;
using ::arude::fs::filter_t;
using ::arude::fs::list_existing;
using ::arude::fs::listing_t;
using ::arude::fs::scan;
using ::arude::fs::scan_error;
using ::arude::fs::scan_result;
using ::arude::fs::scan_root;
using ::arude::fs::scan_roots_c;
using ::arude::fs::watch;
using ::arude::fs::watch_options;
using ::arude::fs::watch_sigs;

} // namespace arude::fs

export namespace arude::detail
{

using ::arude::detail::exception_base_formatter_t;
using ::arude::detail::log_callback;
using ::arude::detail::source_location_formatter_t;

} // namespace arude::detail

#if !(defined ARUDE_NO_CONFIG)

///
/// The configuration interface, re-exported.
/// Everything arude/config.hpp offers, under the same guard: a build that
/// declined the support has none of these names to export, and a module
/// consumer of that build sees the module without them rather than a module
/// that fails to compile.
///
export namespace arude::config
{

using ::arude::config::config_error;
using ::arude::config::document;
using ::arude::config::downgradable_c;
using ::arude::config::downgradable_to_c;
using ::arude::config::exception_t;
using ::arude::config::file_format;
using ::arude::config::if_missing;
using ::arude::config::part_mode;
using ::arude::config::section_c;
using ::arude::config::upgradable_c;

} // namespace arude::config

export namespace arude::config::detail
{

using ::arude::config::detail::config_errors_formatter_t;

} // namespace arude::config::detail

#endif // #if !(defined ARUDE_NO_CONFIG)

#if (defined ARUDE_ENABLE_SQLITE)

///
/// The SQLite wrapper, re-exported.
/// Everything arude/sqlite.hpp offers, under the same guard: a build that did
/// not ask for the wrapper has none of these names to export.
///
export namespace arude::sqlite
{

using ::arude::sqlite::bindable_c;
using ::arude::sqlite::database;
using ::arude::sqlite::exception_t;
using ::arude::sqlite::open_mode;
using ::arude::sqlite::readable_c;
using ::arude::sqlite::savepoint;
using ::arude::sqlite::sqlite_error;
using ::arude::sqlite::statement;
using ::arude::sqlite::transaction;
using ::arude::sqlite::transaction_mode;

} // namespace arude::sqlite

export namespace arude::sqlite::detail
{

using ::arude::sqlite::detail::sqlite_errors_formatter_t;

} // namespace arude::sqlite::detail

#endif // #if (defined ARUDE_ENABLE_SQLITE)

#if !(defined ARUDE_NO_SCRIPT)

///
/// The scripting, re-exported.
/// Everything arude/script.hpp offers, under the same guard: a build that
/// declined scripting has none of these names to export.
///
export namespace arude::script
{

using ::arude::script::access;
using ::arude::script::addon_command;
using ::arude::script::addon_contributions;
using ::arude::script::addon_discovery;
using ::arude::script::addon_failure;
using ::arude::script::addon_grant_t;
using ::arude::script::addon_keybinding;
using ::arude::script::addon_location;
using ::arude::script::addon_manager;
using ::arude::script::addon_manager_options;
using ::arude::script::addon_manager_sigs;
using ::arude::script::addon_manifest;
using ::arude::script::addon_menu_entry;
using ::arude::script::addon_origin;
using ::arude::script::addon_panel;
using ::arude::script::addon_problem;
using ::arude::script::addon_requirement;
using ::arude::script::addon_resolution;
using ::arude::script::addon_setting;
using ::arude::script::addon_setting_type;
using ::arude::script::addon_setting_value_t;
using ::arude::script::addon_state;
using ::arude::script::addon_trust_t;
using ::arude::script::addon_version;
using ::arude::script::application_info;
using ::arude::script::context;
using ::arude::script::context_options;
using ::arude::script::debug_session;
using ::arude::script::deprecated_use;
using ::arude::script::deprecation;
using ::arude::script::descriptor;
using ::arude::script::discover_addons;
using ::arude::script::discovered_addon;
using ::arude::script::element_kind;
using ::arude::script::engine;
using ::arude::script::engine_options;
using ::arude::script::engine_sigs;
using ::arude::script::exception_t;
using ::arude::script::folder_access;
using ::arude::script::folder_backend;
using ::arude::script::generate_stubs;
using ::arude::script::gui_dispatcher;
using ::arude::script::gui_task_t;
using ::arude::script::parameter;
using ::arude::script::parse_addon_manifest;
using ::arude::script::parse_addon_requirement;
using ::arude::script::parse_addon_version;
using ::arude::script::quota_backend;
using ::arude::script::registry;
using ::arude::script::resolve_addons;
using ::arude::script::script_error;
using ::arude::script::to_string;
using ::arude::script::version_comparison;
using ::arude::script::version_constraint;
using ::arude::script::vfs;
using ::arude::script::vfs_backend;
using ::arude::script::vfs_entry;
using ::arude::script::vfs_info;
using ::arude::script::write_mode;

} // namespace arude::script

  #if !(defined ARUDE_NO_NET)

// Built on Asio, which a build with ARUDE_NO_NET has not fetched.
export namespace arude::script
{

using ::arude::script::dap_server;

} // namespace arude::script

  #endif // #if !(defined ARUDE_NO_NET)

export namespace arude::script::detail
{

using ::arude::script::detail::script_errors_formatter_t;

} // namespace arude::script::detail

#endif // #if !(defined ARUDE_NO_SCRIPT)

#if !(defined ARUDE_NO_NET)

///
/// The networking interface, re-exported.
/// Everything arude/net.hpp offers, under the same guard. The wire format in
/// arude::net::detail stays out: it is the implementation, and only its tests use it.
///
export namespace arude::net
{

using ::arude::net::blocking_device;
using ::arude::net::bridge_direction;
using ::arude::net::bridge_flow;
using ::arude::net::bridge_stats;
using ::arude::net::bridged_pair;
using ::arude::net::buffer_list;
using ::arude::net::channel_c;
using ::arude::net::channel_config;
using ::arude::net::channel_count;
using ::arude::net::channel_policy;
using ::arude::net::channel_t;
using ::arude::net::close_info;
using ::arude::net::close_mode;
using ::arude::net::close_reason;
using ::arude::net::com_bridge;
using ::arude::net::com_bridge_config;
using ::arude::net::com_bridge_signals;
using ::arude::net::com_host;
using ::arude::net::com_host_config;
using ::arude::net::com_host_signals;
using ::arude::net::com_io;
using ::arude::net::com_prot;
using ::arude::net::com_prot_config;
using ::arude::net::com_prot_signals;
using ::arude::net::com_role;
using ::arude::net::com_state;
using ::arude::net::com_stats;
using ::arude::net::drop_reason;
using ::arude::net::dropped_message;
using ::arude::net::link_impairment;
using ::arude::net::max_message_id;
using ::arude::net::memory_io;
using ::arude::net::message_id_c;
using ::arude::net::message_id_t;
using ::arude::net::received_message;
using ::arude::net::send_options;
using ::arude::net::socket_io;
using ::arude::net::threaded_io;
using ::arude::net::threaded_io_config;
using ::arude::net::to_channel;
using ::arude::net::to_message_id;

} // namespace arude::net

#endif // #if !(defined ARUDE_NO_NET)
