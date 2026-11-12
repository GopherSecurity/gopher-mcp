# Copyright 2025 Gopher Security, Inc.
# SPDX-License-Identifier: Apache-2.0

# Test executables
# Core tests

# Include filter tests subdirectory
add_subdirectory(filter)
add_executable(test_variant core/test_variant.cc)
add_executable(test_variant_extensive core/test_variant_extensive.cc)
add_executable(test_variant_advanced core/test_variant_advanced.cc)
add_executable(test_optional core/test_optional.cc)
add_executable(test_optional_extensive core/test_optional_extensive.cc)
add_executable(test_optional_advanced core/test_optional_advanced.cc)
add_executable(test_mcp_type_helpers core/test_mcp_type_helpers.cc)
add_executable(test_mcp_types core/test_mcp_types.cc)
add_executable(test_compat core/test_compat.cc)
add_executable(test_buffer core/test_buffer.cc)
# JSON serialization tests
add_executable(test_mcp_serialization json/test_mcp_serialization.cc)
add_executable(test_nested_json_fidelity json/test_nested_json_fidelity.cc)
add_executable(test_json_nesting_depth json/test_json_nesting_depth.cc)
add_executable(test_request_id_range json/test_request_id_range.cc)
add_executable(test_resource_content_shapes json/test_resource_content_shapes.cc)
add_executable(test_mcp_serialization_extensive json/test_mcp_serialization_extensive.cc)
add_executable(test_template_serialization json/test_template_serialization.cc)
add_executable(test_short_json_api json/test_short_json_api.cc)
# Server tests
add_executable(test_mcp_server_responses server/test_mcp_server_responses.cc)
add_executable(test_resource_read server/test_resource_read.cc)
add_executable(test_unknown_tool server/test_unknown_tool.cc)
add_executable(test_list_paging server/test_list_paging.cc)
add_executable(test_elicitation_gate server/test_elicitation_gate.cc)
add_executable(test_server_info_meta server/test_server_info_meta.cc)
add_executable(test_completion server/test_completion.cc)
add_executable(test_tasks protocol/test_tasks.cc)
add_executable(test_tasks_server server/test_tasks_server.cc)
add_executable(test_extensions_capabilities server/test_extensions_capabilities.cc)
add_executable(test_request_cancellation server/test_request_cancellation.cc)
add_executable(test_request_record_lifetime server/test_request_record_lifetime.cc)
add_executable(test_trace_server server/test_trace_server.cc)
add_executable(test_trace_context protocol/test_trace_context.cc)
add_executable(test_resource_templates server/test_resource_templates.cc)
add_executable(test_schema_examples conformance/test_schema_examples.cc)
add_executable(test_session_manager_capacity server/test_session_manager_capacity.cc)
add_executable(test_session_transport_binding server/test_session_transport_binding.cc)
add_executable(test_legacy_dispatch_session server/test_legacy_dispatch_session.cc)
add_executable(test_empty_result_shape server/test_empty_result_shape.cc)
add_executable(test_server_capability_shapes server/test_server_capability_shapes.cc)
add_executable(test_cache_hints server/test_cache_hints.cc)
add_executable(test_structured_tool_output server/test_structured_tool_output.cc)
add_executable(test_content_annotations server/test_content_annotations.cc)
add_executable(test_ask_client server/test_ask_client.cc)
add_executable(test_deferred_handler server/test_deferred_handler.cc)
add_executable(test_drop_session_stream server/test_drop_session_stream.cc)
add_executable(test_prompt_arguments server/test_prompt_arguments.cc)
add_executable(test_answer_with_input server/test_answer_with_input.cc)
add_executable(test_request_state_sealing server/test_request_state_sealing.cc)
add_executable(test_listen_registry server/test_listen_registry.cc)
# CORS tests
# Event tests
add_executable(test_event_loop event/test_event_loop.cc)
add_executable(test_timer_lifetime event/test_timer_lifetime.cc)
add_executable(test_deferred_delete_ordering event/test_deferred_delete_ordering.cc)
add_executable(test_dispatcher_teardown event/test_dispatcher_teardown.cc)

# Network tests
add_executable(test_io_socket_handle network/test_io_socket_handle.cc)
add_executable(test_address network/test_address.cc)
add_executable(test_socket network/test_socket.cc)
add_executable(test_socket_interface network/test_socket_interface.cc)
add_executable(test_socket_option network/test_socket_option.cc)
add_executable(test_transport_socket network/test_transport_socket.cc)
add_executable(test_filter network/test_filter.cc)
add_executable(test_connection_impl network/test_connection_impl.cc)
add_executable(test_connection_state_fixes network/test_connection_state_fixes.cc)
add_executable(test_connection_race_condition_fixes network/test_connection_race_condition_fixes.cc)
add_executable(test_use_after_free_fixes network/test_use_after_free_fixes.cc)
add_executable(test_connection_manager_callback_fixes network/test_connection_manager_callback_fixes.cc)
add_executable(test_listener_impl network/test_listener_impl.cc)
add_executable(test_tcp_listener network/test_tcp_listener.cc)
add_executable(test_connection_manager_impl network/test_connection_manager_impl.cc)

# Stream info tests
add_executable(test_stream_info_impl stream_info/test_stream_info_impl.cc)

# Transport tests
add_executable(test_stdio_transport_socket transport/test_stdio_transport_socket.cc)
add_executable(test_http_sse_transport_socket transport/test_http_sse_transport_socket.cc)
add_executable(test_http_sse_transport_socket_simple transport/test_http_sse_transport_socket_simple.cc)
add_executable(test_sse_connection_fixes transport/test_sse_connection_fixes.cc)
add_executable(test_stdio_pipe_bridge transport/test_stdio_pipe_bridge.cc)

# SSL/TLS transport tests
add_executable(test_ssl_context transport/test_ssl_context.cc)
add_executable(test_ssl_transport_socket transport/test_ssl_transport_socket.cc)
add_executable(test_ssl_state_machine transport/test_ssl_state_machine.cc)
add_executable(test_ssl_error_queue transport/test_ssl_error_queue.cc)
add_executable(test_https_sse_factory transport/test_https_sse_factory.cc)
add_executable(test_ssl_integration transport/test_ssl_integration.cc)
add_executable(test_ssl_transport transport/test_ssl_transport.cc)
add_executable(test_close_socket_guard transport/test_close_socket_guard.cc)
add_executable(test_ssl_handshake_timer_fix transport/test_ssl_handshake_timer_fix.cc)

# TCP transport tests
add_executable(test_tcp_transport_socket transport/test_tcp_transport_socket.cc)

# Full stack transport tests
add_executable(test_full_stack_transport transport/test_full_stack_transport.cc)

# Application base refactored test
add_executable(test_application_base_refactored test_application_base_refactored.cc)

# Transport socket state machine test
add_executable(test_transport_socket_state_machine transport/test_transport_socket_state_machine.cc)

# HTTP parser tests
add_executable(test_http_parser http/test_http_parser.cc)
add_executable(test_llhttp_parser http/test_llhttp_parser.cc)
add_executable(test_nghttp2_parser http/test_nghttp2_parser.cc)
add_executable(test_sse_parser http/test_sse_parser.cc)

# Integration test for HttpAsyncClient (real IO against a localhost listener)
add_executable(test_http_async_client http/test_http_async_client.cc)

# Transport layer tests (low-level transport/pipe/socket testing)
add_executable(test_stdio_echo_server transport/test_stdio_echo_server.cc)
add_executable(test_stdio_echo_client transport/test_stdio_echo_client.cc)

# Advanced example tests
add_executable(test_stdio_echo_client_advanced test_stdio_echo_client_advanced.cc)
add_executable(test_stdio_echo_server_advanced test_stdio_echo_server_advanced.cc)

# TCP echo tests
add_executable(test_tcp_echo_client_basic test_tcp_echo_client_basic.cc)
add_executable(test_tcp_echo_server_basic test_tcp_echo_server_basic.cc)

# MCP tests
add_executable(test_mcp_connection_manager network/test_mcp_connection_manager.cc)
add_executable(test_connection_manager connection/test_connection_manager.cc)
add_executable(test_endpoint_resolution connection/test_endpoint_resolution.cc)
add_executable(test_client_disconnect_fixes client/test_client_disconnect_fixes.cc)
add_executable(test_client_reconnection_and_logging client/test_client_reconnection_and_logging.cc)
add_executable(test_client_idle_timeout client/test_client_idle_timeout.cc)
add_executable(test_client_connection_check_threading client/test_client_connection_check_threading.cc)
add_executable(test_streamable_http_transport client/test_streamable_http_transport.cc)
add_executable(test_streamable_http_client_session client/test_streamable_http_client_session.cc)
add_executable(test_streamable_http_client_streams client/test_streamable_http_client_streams.cc)
add_executable(test_transport_probe client/test_transport_probe.cc)
add_executable(test_client_transport_autodetect integration/test_client_transport_autodetect.cc)
add_executable(test_client_tls_verification integration/test_client_tls_verification.cc)

# Interop: driven against a server built on the official SDK. Kept out of
# `make test` because it needs Node and a package install; `make
# test-interop` runs it, and it skips rather than fails where those are
# absent, so that not having Node is not the same as being broken.
add_executable(test_client_vs_official_server EXCLUDE_FROM_ALL
    interop/test_client_vs_official_server.cc)

# The server the official SDK's client is pointed at. Built only for the
# interop suites, same as the suites themselves.
add_executable(gopher_interop_server EXCLUDE_FROM_ALL
    interop/interop_server_main.cc)

# The other direction: the official SDK's client, driven against that
# server. Same treatment — needs Node, so it stays out of `make test`.
add_executable(test_official_client_vs_server EXCLUDE_FROM_ALL
    interop/test_official_client_vs_server.cc)
add_executable(test_builders core/test_builders.cc)

# MCP Client threading tests 
add_executable(test_mcp_client_threading client/test_mcp_client_threading.cc)

# MCP Client memory tests (leak detection, RAII verification)
add_executable(test_mcp_client_memory client/test_mcp_client_memory.cc)

# Connection promise fix tests
add_executable(test_connection_promise_fix client/test_connection_promise_fix.cc)

# MCP Client notification handler tests
add_executable(test_mcp_client_notifications client/test_mcp_client_notifications.cc)

# C API tests
if(BUILD_C_API)
    # Tests using new opaque handle API
    add_executable(test_c_api_types_simple c_api/test_c_api_types_simple.cc)
    add_executable(test_mcp_c_raii c_api/test_mcp_c_raii.cc)
    add_executable(test_c_types_impl c_api/test_c_types_impl.cc)
    add_executable(test_c_memory_impl c_api/test_c_memory_impl.cc)
    add_executable(test_c_collections_impl c_api/test_c_collections_impl.cc)
    add_executable(test_c_api_json_simple c_api/test_c_api_json_simple.cc)
    add_executable(test_c_api_json c_api/test_c_api_json.cc)
    add_executable(test_json_api_unified c_api/test_json_api_unified.cc)
    add_executable(test_mcp_c_filter_api c_api/test_mcp_c_filter_api.cc)
    add_executable(test_mcp_c_filter_chain c_api/test_mcp_c_filter_chain.cc)
    add_executable(test_mcp_c_filter_chain_exception_safety c_api/test_mcp_c_filter_chain_exception_safety.cc)
    add_executable(test_mcp_c_filter_buffer c_api/test_mcp_c_filter_buffer.cc)
    add_executable(test_mcp_c_filter_chain_threading c_api/test_mcp_c_filter_chain_threading.cc)
    add_executable(test_mcp_c_filter_events c_api/test_mcp_c_filter_events.cc)
    add_executable(test_mcp_c_logging_api c_api/test_mcp_c_logging_api.cc)
    add_executable(test_handle_manager c_api/test_handle_manager.cc)
    add_executable(test_json_chain_creation c_api/test_json_chain_creation.cc)
    add_executable(test_json_chain_creation_simple c_api/test_json_chain_creation_simple.cc)
    add_executable(test_chain_from_json c_api/test_chain_from_json.cc)
    add_executable(test_unified_chain_handles c_api/test_unified_chain_handles.cc)
    add_executable(test_filter_only_api c_api/test_filter_only_api.cc)
    add_executable(test_filter_only_api_simple c_api/test_filter_only_api_simple.cc)
    add_executable(test_filter_registration_simple c_api/test_filter_registration_simple.cc)
    add_executable(test_async_filter_queue c_api/test_async_filter_queue.cc)

    # Old tests removed - they used obsolete struct-based API:
    # - test_c_api_basic.cc
    # - test_c_api_types.cc  
    # - test_c_api_builders.cc
    # - test_c_api_type_helpers.cc
    # - test_c_api_protocol_types.cc
    # - test_c_api_memory.cc
    # - test_ffi_improvements.cc (used archived headers)
endif()

# Network tests for recent fixes
add_executable(test_connection_pool_callbacks network/test_connection_pool_callbacks.cc)
add_executable(test_connection_utility network/test_connection_utility.cc)
add_executable(test_listener_filter_chain network/test_listener_filter_chain.cc)
add_executable(test_listener_filter_chain_simple network/test_listener_filter_chain_simple.cc)
add_executable(test_thread_safety_extended network/test_thread_safety_extended.cc)
add_executable(test_connection_state_machine network/test_connection_state_machine.cc)
add_executable(test_filter_chain_state_machine network/test_filter_chain_state_machine.cc)

# Real IO integration tests (using real sockets instead of mocks)
add_executable(test_event_loop_real_io event/test_event_loop_real_io.cc)
add_executable(test_connection_manager_real_io network/test_connection_manager_real_io.cc)
add_executable(test_connection_pool_pending_timeout network/test_connection_pool_pending_timeout.cc)
add_executable(test_event_handling integration/test_event_handling.cc)

# Link libraries
target_link_libraries(test_variant 
    gtest 
    gtest_main
    Threads::Threads
)

target_link_libraries(test_variant_extensive
    gtest 
    gtest_main
    Threads::Threads
)

target_link_libraries(test_variant_advanced
    gtest 
    gtest_main
    Threads::Threads
)

target_link_libraries(test_optional
    gtest 
    gtest_main
    Threads::Threads
)

target_link_libraries(test_optional_extensive
    gtest 
    gtest_main
    Threads::Threads
)

target_link_libraries(test_optional_advanced
    gtest 
    gtest_main
    Threads::Threads
)

target_link_libraries(test_mcp_type_helpers
    gopher-mcp
    gtest 
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_mcp_types
    gopher-mcp
    gtest 
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_compat
    gtest 
    gtest_main
    Threads::Threads
)

target_link_libraries(test_buffer
    gopher-mcp
    gtest 
    gtest_main
    Threads::Threads
)

target_link_libraries(test_mcp_serialization
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_request_id_range
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_json_nesting_depth
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_nested_json_fidelity
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_resource_content_shapes
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_mcp_server_responses
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_resource_read
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
target_link_libraries(test_unknown_tool
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_list_paging
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_elicitation_gate
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_server_info_meta
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
target_link_libraries(test_completion
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
target_link_libraries(test_tasks
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
target_link_libraries(test_tasks_server
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
target_link_libraries(test_extensions_capabilities
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
target_link_libraries(test_request_cancellation
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
target_link_libraries(test_request_record_lifetime
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
target_link_libraries(test_trace_server
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
target_link_libraries(test_trace_context
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_resource_templates
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_schema_examples
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
target_compile_definitions(test_schema_examples PRIVATE
    GOPHER_SCHEMA_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/conformance/fixtures/2026-07-28"
)

target_link_libraries(test_session_manager_capacity
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_session_transport_binding
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_legacy_dispatch_session
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_empty_result_shape
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_server_capability_shapes
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_cache_hints
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_structured_tool_output
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_content_annotations
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_ask_client
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_deferred_handler
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_drop_session_stream
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_prompt_arguments
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)



target_link_libraries(test_mcp_serialization_extensive
    gopher-mcp
    gtest 
    gtest_main
    Threads::Threads
)

target_link_libraries(test_template_serialization
    gopher-mcp
    gtest 
    gtest_main
    Threads::Threads
)

target_link_libraries(test_event_loop
    gopher-mcp-event
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_timer_lifetime
    gopher-mcp-event
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_dispatcher_teardown
    gopher-mcp-event
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_deferred_delete_ordering
    gopher-mcp-event
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_short_json_api
    gopher-mcp
    gtest 
    gtest_main
    Threads::Threads
)

# Network test libraries
target_link_libraries(test_io_socket_handle
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_address
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_socket
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_socket_interface
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_socket_option
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_transport_socket
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_filter
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_connection_impl
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_connection_state_fixes
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_connection_race_condition_fixes
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_use_after_free_fixes
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_connection_manager_callback_fixes
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_listener_impl
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_tcp_listener
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_connection_manager_impl
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

# Stream info test libraries
target_link_libraries(test_stream_info_impl
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

# Transport test libraries
target_link_libraries(test_stdio_transport_socket
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)


target_link_libraries(test_http_sse_transport_socket
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_http_sse_transport_socket
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_http_sse_transport_socket_simple
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_sse_connection_fixes
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

# SSL/TLS transport test libraries
target_link_libraries(test_ssl_context
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
)

target_link_libraries(test_ssl_transport_socket
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
)

target_link_libraries(test_ssl_state_machine
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
)

target_link_libraries(test_ssl_error_queue
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
)

target_link_libraries(test_https_sse_factory
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
)

target_link_libraries(test_ssl_integration
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
)

target_link_libraries(test_ssl_transport
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
)

target_link_libraries(test_close_socket_guard
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_ssl_handshake_timer_fix
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
)

target_link_libraries(test_tcp_transport_socket
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_full_stack_transport
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
)

target_link_libraries(test_application_base_refactored
    gopher-mcp
    gopher-mcp-event
    gopher-mcp-logging
    gtest
    gmock
    gtest_main
    Threads::Threads
    fmt::fmt
)

# Transport socket state machine test libraries
target_link_libraries(test_transport_socket_state_machine
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

# HTTP parser test libraries
target_link_libraries(test_http_parser
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_llhttp_parser
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_nghttp2_parser
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_sse_parser
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_http_async_client
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_stdio_echo_server
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_stdio_echo_client
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_stdio_pipe_bridge
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

# Advanced example test libraries
target_link_libraries(test_stdio_echo_client_advanced
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_stdio_echo_server_advanced
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

# TCP echo test libraries
target_link_libraries(test_tcp_echo_client_basic
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_tcp_echo_server_basic
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

# MCP test libraries
target_link_libraries(test_mcp_connection_manager
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_connection_manager
    gopher-mcp
    gopher-mcp-event
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_endpoint_resolution
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_client_disconnect_fixes
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_client_reconnection_and_logging
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_client_idle_timeout
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_client_connection_check_threading
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_streamable_http_transport
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_streamable_http_client_session
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_streamable_http_client_streams
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_transport_probe
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_client_transport_autodetect
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_client_tls_verification
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
)

target_link_libraries(test_client_vs_official_server
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
target_compile_definitions(test_client_vs_official_server PRIVATE
    GOPHER_INTEROP_SERVER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/interop/reference-server-ts")

target_link_libraries(gopher_interop_server
    gopher-mcp
    gopher-mcp-logging
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_official_client_vs_server
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_compile_definitions(test_official_client_vs_server PRIVATE
    GOPHER_INTEROP_CLIENT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/interop/official-client-ts"
    GOPHER_INTEROP_SERVER_BIN="$<TARGET_FILE:gopher_interop_server>")

add_dependencies(test_official_client_vs_server gopher_interop_server)

# The same two directions against the official Python SDK, the only
# released SDK that speaks 2026-07-28. Run by `make test-interop`, which
# creates the virtualenv they use; they skip rather than fail without it.
add_executable(test_client_vs_python_server EXCLUDE_FROM_ALL
    interop/test_client_vs_python_server.cc)
add_executable(test_python_client_vs_server EXCLUDE_FROM_ALL
    interop/test_python_client_vs_server.cc)

target_link_libraries(test_client_vs_python_server
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
target_compile_definitions(test_client_vs_python_server PRIVATE
    GOPHER_INTEROP_PYTHON="${CMAKE_CURRENT_SOURCE_DIR}/interop/.venv-py/bin/python"
    GOPHER_INTEROP_PY_SERVER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/interop/reference-server-py")

target_link_libraries(test_python_client_vs_server
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
target_compile_definitions(test_python_client_vs_server PRIVATE
    GOPHER_INTEROP_PYTHON="${CMAKE_CURRENT_SOURCE_DIR}/interop/.venv-py/bin/python"
    GOPHER_INTEROP_PY_CLIENT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/interop/official-client-py"
    GOPHER_INTEROP_SERVER_BIN="$<TARGET_FILE:gopher_interop_server>")
add_dependencies(test_python_client_vs_server gopher_interop_server)

target_link_libraries(test_builders
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

# MCP Client threading tests
target_link_libraries(test_mcp_client_threading
    gopher-mcp
    gopher-mcp-event
    gopher-mcp-logging
    gtest
    gmock
    gtest_main
    Threads::Threads
    fmt::fmt
)

# MCP Client memory tests
target_link_libraries(test_mcp_client_memory
    gopher-mcp
    gopher-mcp-event
    gopher-mcp-logging
    gtest
    gmock
    gtest_main
    Threads::Threads
    fmt::fmt
)

# Connection promise fix tests
target_link_libraries(test_connection_promise_fix
    gopher-mcp
    gopher-mcp-event
    gtest
    gmock
    gtest_main
    Threads::Threads
)

# MCP Client notification handler tests
target_link_libraries(test_mcp_client_notifications
    gopher-mcp
    gopher-mcp-event
    gopher-mcp-logging
    gtest
    gmock
    gtest_main
    Threads::Threads
    fmt::fmt
)

# Link libraries for C API tests
if(BUILD_C_API)
    # Test for new opaque handle C API types
    target_link_libraries(test_c_api_types_simple
        gopher-mcp
        gopher_mcp_c
        gtest
        gtest_main
        Threads::Threads
    )
    
    # RAII utilities test (comprehensive with all edge cases)
    # Disable atexit leak checker for tests since some tests intentionally leave resources tracked
    target_compile_definitions(test_mcp_c_raii PRIVATE MCP_RAII_DISABLE_ATEXIT)
    
    # New comprehensive implementation tests
    target_link_libraries(test_c_types_impl
        gopher-mcp
        gopher_mcp_c
        gtest
        gtest_main
        Threads::Threads
    )
    
    target_link_libraries(test_c_memory_impl
        gopher-mcp
        gopher_mcp_c
        gtest
        gtest_main
        Threads::Threads
    )
    
    target_link_libraries(test_c_collections_impl
        gopher-mcp
        gopher_mcp_c
        gtest
        gtest_main
        Threads::Threads
    )
    
    target_link_libraries(test_c_api_json_simple
        gopher-mcp
        gopher_mcp_c
        gtest
        gtest_main
        Threads::Threads
    )
    
    target_link_libraries(test_c_api_json
        gopher-mcp
        gopher_mcp_c
        gtest
        gtest_main
        Threads::Threads
    )
    
    target_link_libraries(test_json_api_unified
        gopher-mcp
        gopher_mcp_c
        gtest
        gtest_main
        Threads::Threads
    )
    
    target_link_libraries(test_mcp_c_filter_api
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        ${OPENSSL_LIBRARIES}
        gtest
        gmock
        gtest_main
        Threads::Threads
    )
    if(NGHTTP2_FOUND)
        target_link_directories(test_mcp_c_filter_api PRIVATE ${NGHTTP2_LIBRARY_DIRS})
        target_link_libraries(test_mcp_c_filter_api ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_mcp_c_filter_api llhttp)
    endif()
    
    target_link_libraries(test_mcp_c_filter_chain
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        ${OPENSSL_LIBRARIES}
        gtest
        gmock
        gtest_main
        Threads::Threads
    )
    if(NGHTTP2_FOUND)
        target_link_directories(test_mcp_c_filter_chain PRIVATE ${NGHTTP2_LIBRARY_DIRS})
        target_link_libraries(test_mcp_c_filter_chain ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_mcp_c_filter_chain llhttp)
    endif()
    
    target_link_libraries(test_mcp_c_filter_chain_exception_safety
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        ${OPENSSL_LIBRARIES}
        gtest
        gmock
        gtest_main
        Threads::Threads
    )
    if(NGHTTP2_FOUND)
        target_link_directories(test_mcp_c_filter_chain_exception_safety PRIVATE ${NGHTTP2_LIBRARY_DIRS})
        target_link_libraries(test_mcp_c_filter_chain_exception_safety ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_mcp_c_filter_chain_exception_safety llhttp)
    endif()
    
    target_link_libraries(test_mcp_c_filter_buffer
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        ${OPENSSL_LIBRARIES}
        gtest
        gmock
        gtest_main
        Threads::Threads
    )
    if(NGHTTP2_FOUND)
        target_link_directories(test_mcp_c_filter_buffer PRIVATE ${NGHTTP2_LIBRARY_DIRS})
        target_link_libraries(test_mcp_c_filter_buffer ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_mcp_c_filter_buffer llhttp)
    endif()
    
    target_link_libraries(test_mcp_c_filter_chain_threading
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        ${OPENSSL_LIBRARIES}
        gtest
        gmock
        gtest_main
        Threads::Threads
    )
    if(NGHTTP2_FOUND)
        target_link_directories(test_mcp_c_filter_chain_threading PRIVATE ${NGHTTP2_LIBRARY_DIRS})
        target_link_libraries(test_mcp_c_filter_chain_threading ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_mcp_c_filter_chain_threading llhttp)
    endif()

    target_link_libraries(test_mcp_c_filter_events
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        ${OPENSSL_LIBRARIES}
        gtest
        gmock
        gtest_main
        Threads::Threads
    )
    if(NGHTTP2_FOUND)
        target_link_directories(test_mcp_c_filter_events PRIVATE ${NGHTTP2_LIBRARY_DIRS})
        target_link_libraries(test_mcp_c_filter_events ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_mcp_c_filter_events llhttp)
    endif()

    target_link_libraries(test_mcp_c_logging_api
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        gopher-mcp-logging-static
        ${LIBEVENT_LIBRARIES}
        ${OPENSSL_LIBRARIES}
        gtest
        gtest_main
        Threads::Threads
    )
    if(NGHTTP2_FOUND)
        target_link_libraries(test_mcp_c_logging_api ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_mcp_c_logging_api llhttp)
    endif()
    
    target_link_libraries(test_handle_manager
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        gtest
        gtest_main
        Threads::Threads
    )
    
    target_link_libraries(test_json_chain_creation
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        gopher-mcp-logging-static
        ${LIBEVENT_LIBRARIES}
        ${OPENSSL_LIBRARIES}
        gtest
        gtest_main
        Threads::Threads
    )
    if(NGHTTP2_FOUND)
        target_link_libraries(test_json_chain_creation ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_json_chain_creation llhttp)
    endif()
    
    target_link_libraries(test_json_chain_creation_simple
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        gtest
        gtest_main
        Threads::Threads
    )
    
    target_link_libraries(test_chain_from_json
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        gtest
        gtest_main
        Threads::Threads
    )
    
    if(NGHTTP2_FOUND)
        target_link_libraries(test_chain_from_json ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_chain_from_json llhttp)
    endif()
    
    target_link_libraries(test_unified_chain_handles
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        gtest
        gtest_main
        Threads::Threads
    )
    
    if(NGHTTP2_FOUND)
        target_link_libraries(test_unified_chain_handles ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_unified_chain_handles llhttp)
    endif()

    target_link_libraries(test_filter_only_api
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        gtest
        gtest_main
        Threads::Threads
    )

    if(NGHTTP2_FOUND)
        target_link_libraries(test_filter_only_api ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_filter_only_api llhttp)
    endif()

    # Simple version of filter-only API test (without dispatcher complexity)
    target_link_libraries(test_filter_only_api_simple
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        gtest
        gtest_main
        Threads::Threads
    )

    if(NGHTTP2_FOUND)
        target_link_libraries(test_filter_only_api_simple ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_filter_only_api_simple llhttp)
    endif()

    # Simple filter registration test (verifies all core filters are registered)
    target_link_libraries(test_filter_registration_simple
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        gtest
        gtest_main
        Threads::Threads
    )

    if(NGHTTP2_FOUND)
        target_link_libraries(test_filter_registration_simple ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_filter_registration_simple llhttp)
    endif()

    # Async filter queue test
    target_link_libraries(test_async_filter_queue
        gopher_mcp_c_static
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        ${OPENSSL_LIBRARIES}
        gtest
        gtest_main
        Threads::Threads
    )

    if(NGHTTP2_FOUND)
        target_link_libraries(test_async_filter_queue ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_async_filter_queue llhttp)
    endif()

    target_link_libraries(test_mcp_c_raii
        gopher_mcp_c_static  # Use static library for access to internal symbols
        gopher-mcp-static
        gopher-mcp-event-static
        ${LIBEVENT_LIBRARIES}
        ${OPENSSL_LIBRARIES}
        gtest
        gtest_main
        Threads::Threads
    )
    if(NGHTTP2_FOUND)
        target_link_directories(test_mcp_c_raii PRIVATE ${NGHTTP2_LIBRARY_DIRS})
        target_link_libraries(test_mcp_c_raii ${NGHTTP2_LIBRARIES})
    endif()
    if(LLHTTP_FOUND)
        target_link_libraries(test_mcp_c_raii llhttp)
    endif()
endif()

# Link libraries for new tests
target_link_libraries(test_connection_pool_callbacks
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_connection_utility
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_listener_filter_chain
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_listener_filter_chain_simple
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_thread_safety_extended
    gopher-mcp-event
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_connection_state_machine
    gopher-mcp-event
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_filter_chain_state_machine
    gopher-mcp-event
    gopher-mcp
    gtest
    gmock
    gtest_main
    Threads::Threads
)

# Link libraries for real IO tests
target_link_libraries(test_event_loop_real_io
    gopher-mcp-event
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_connection_manager_real_io
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_connection_pool_pending_timeout
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_event_handling
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)

# Add tests
add_test(NAME VariantTest COMMAND test_variant)
add_test(NAME VariantExtensiveTest COMMAND test_variant_extensive)
add_test(NAME VariantAdvancedTest COMMAND test_variant_advanced)
add_test(NAME OptionalTest COMMAND test_optional)
add_test(NAME OptionalExtensiveTest COMMAND test_optional_extensive)
add_test(NAME OptionalAdvancedTest COMMAND test_optional_advanced)
add_test(NAME MCPTypeHelpersTest COMMAND test_mcp_type_helpers)
add_test(NAME MCPTypesTest COMMAND test_mcp_types)
add_test(NAME CompatTest COMMAND test_compat)
add_test(NAME BufferTest COMMAND test_buffer)
add_test(NAME McpSerializationTest COMMAND test_mcp_serialization)
add_test(NAME NestedJsonFidelityTest COMMAND test_nested_json_fidelity)
add_test(NAME JsonNestingDepthTest COMMAND test_json_nesting_depth)
add_test(NAME RequestIdRangeTest COMMAND test_request_id_range)
add_test(NAME ResourceContentShapesTest COMMAND test_resource_content_shapes)
add_test(NAME McpSerializationExtensiveTest COMMAND test_mcp_serialization_extensive)
add_test(NAME TemplateSerializationTest COMMAND test_template_serialization)
add_test(NAME McpServerResponsesTest COMMAND test_mcp_server_responses)
add_test(NAME ResourceReadTest COMMAND test_resource_read)
add_test(NAME UnknownToolTest COMMAND test_unknown_tool)
add_test(NAME ListPagingTest COMMAND test_list_paging)
add_test(NAME ElicitationGateTest COMMAND test_elicitation_gate)
add_test(NAME ServerInfoMetaTest COMMAND test_server_info_meta)
add_test(NAME CompletionTest COMMAND test_completion)
add_test(NAME TasksTest COMMAND test_tasks)
add_test(NAME TasksServerTest COMMAND test_tasks_server)
add_test(NAME ExtensionsCapabilitiesTest COMMAND test_extensions_capabilities)
add_test(NAME RequestCancellationTest COMMAND test_request_cancellation)
add_test(NAME RequestRecordLifetimeTest COMMAND test_request_record_lifetime)
add_test(NAME TraceServerTest COMMAND test_trace_server)
add_test(NAME TraceContextTest COMMAND test_trace_context)
add_test(NAME ResourceTemplatesTest COMMAND test_resource_templates)
add_test(NAME SchemaExamplesTest COMMAND test_schema_examples)
add_test(NAME SessionManagerCapacityTest COMMAND test_session_manager_capacity)
add_test(NAME SessionTransportBindingTest COMMAND test_session_transport_binding)
add_test(NAME LegacyDispatchSessionTest COMMAND test_legacy_dispatch_session)
add_test(NAME EmptyResultShapeTest COMMAND test_empty_result_shape)
add_test(NAME ServerCapabilityShapesTest COMMAND test_server_capability_shapes)
add_test(NAME CacheHintsTest COMMAND test_cache_hints)
add_test(NAME StructuredToolOutputTest COMMAND test_structured_tool_output)
add_test(NAME ContentAnnotationsTest COMMAND test_content_annotations)
add_test(NAME AskClientTest COMMAND test_ask_client)
add_test(NAME DeferredHandlerTest COMMAND test_deferred_handler)
add_test(NAME DropSessionStreamTest COMMAND test_drop_session_stream)
add_test(NAME PromptArgumentsTest COMMAND test_prompt_arguments)

target_link_libraries(test_answer_with_input
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)

target_link_libraries(test_request_state_sealing
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
add_test(NAME AnswerWithInputTest COMMAND test_answer_with_input)
add_test(NAME RequestStateSealingTest COMMAND test_request_state_sealing)

target_link_libraries(test_listen_registry
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
add_test(NAME ListenRegistryTest COMMAND test_listen_registry)
add_test(NAME EventLoopTest COMMAND test_event_loop)
add_test(NAME TimerLifetimeTest COMMAND test_timer_lifetime)
add_test(NAME DeferredDeleteOrderingTest COMMAND test_deferred_delete_ordering)
add_test(NAME DispatcherTeardownTest COMMAND test_dispatcher_teardown)

# Network tests
add_test(NAME IoSocketHandleTest COMMAND test_io_socket_handle)
add_test(NAME AddressTest COMMAND test_address)
add_test(NAME SocketTest COMMAND test_socket)
add_test(NAME SocketInterfaceTest COMMAND test_socket_interface)
add_test(NAME SocketOptionTest COMMAND test_socket_option)
add_test(NAME TransportSocketTest COMMAND test_transport_socket)
add_test(NAME FilterTest COMMAND test_filter)
add_test(NAME ConnectionImplTest COMMAND test_connection_impl)
add_test(NAME ListenerImplTest COMMAND test_listener_impl)
add_test(NAME TcpListenerTest COMMAND test_tcp_listener)
add_test(NAME ConnectionManagerImplTest COMMAND test_connection_manager_impl)

# Stream info tests
add_test(NAME StreamInfoImplTest COMMAND test_stream_info_impl)

# Transport tests
add_test(NAME StdioTransportSocketTest COMMAND test_stdio_transport_socket)
add_test(NAME HttpSseTransportSocketTest COMMAND test_http_sse_transport_socket)
add_test(NAME HttpSseTransportSocketSimpleTest COMMAND test_http_sse_transport_socket_simple)
add_test(NAME StdioPipeBridgeTest COMMAND test_stdio_pipe_bridge)

# SSL/TLS transport tests
add_test(NAME SslContextTest COMMAND test_ssl_context)
add_test(NAME SslTransportSocketTest COMMAND test_ssl_transport_socket)
add_test(NAME SslStateMachineTest COMMAND test_ssl_state_machine)
add_test(NAME SslErrorQueueTest COMMAND test_ssl_error_queue)
add_test(NAME HttpsSseFactoryTest COMMAND test_https_sse_factory)
add_test(NAME SslIntegrationTest COMMAND test_ssl_integration)
add_test(NAME SslTransportTest COMMAND test_ssl_transport)

# HTTP SSE state machine test

# Transport socket state machine test
add_test(NAME TransportSocketStateMachineTest COMMAND test_transport_socket_state_machine)

# HTTP parser tests
add_test(NAME HttpParserTest COMMAND test_http_parser)
add_test(NAME LLHttpParserTest COMMAND test_llhttp_parser)
add_test(NAME Nghttp2ParserTest COMMAND test_nghttp2_parser)
add_test(NAME SseParserTest COMMAND test_sse_parser)
add_test(NAME HttpAsyncClientTest COMMAND test_http_async_client)
add_test(NAME StdioEchoServerTest COMMAND test_stdio_echo_server)
add_test(NAME StdioEchoClientTest COMMAND test_stdio_echo_client)

# Advanced example tests
add_test(NAME StdioEchoClientAdvancedTest COMMAND test_stdio_echo_client_advanced)
add_test(NAME StdioEchoServerAdvancedTest COMMAND test_stdio_echo_server_advanced)

# TCP echo tests
add_test(NAME TcpEchoClientBasicTest COMMAND test_tcp_echo_client_basic)
add_test(NAME TcpEchoServerBasicTest COMMAND test_tcp_echo_server_basic)

# TCP transport socket test
add_test(NAME TcpTransportSocketTest COMMAND test_tcp_transport_socket)

# Full stack transport test
add_test(NAME FullStackTransportTest COMMAND test_full_stack_transport)


# MCP tests
add_test(NAME McpConnectionManagerTest COMMAND test_mcp_connection_manager)
add_test(NAME ConnectionManagerTest COMMAND test_connection_manager)
add_test(NAME EndpointResolutionTest COMMAND test_endpoint_resolution)
add_test(NAME BuildersTest COMMAND test_builders)
add_test(NAME McpClientThreadingTest COMMAND test_mcp_client_threading)
add_test(NAME McpClientMemoryTest COMMAND test_mcp_client_memory)
add_test(NAME McpClientNotificationTest COMMAND test_mcp_client_notifications)
add_test(NAME StreamableHttpClientSessionTest COMMAND test_streamable_http_client_session)
add_test(NAME StreamableHttpClientStreamTest COMMAND test_streamable_http_client_streams)
add_test(NAME TransportProbeTest COMMAND test_transport_probe)
add_test(NAME TransportAutodetectTest COMMAND test_client_transport_autodetect)
add_test(NAME ClientTlsVerificationTest COMMAND test_client_tls_verification)

# New tests for recent fixes
add_test(NAME ConnectionPoolCallbacksTest COMMAND test_connection_pool_callbacks)
add_test(NAME ConnectionUtilityTest COMMAND test_connection_utility)
add_test(NAME ListenerFilterChainTest COMMAND test_listener_filter_chain)
add_test(NAME ListenerFilterChainSimpleTest COMMAND test_listener_filter_chain_simple)
add_test(NAME ThreadSafetyExtendedTest COMMAND test_thread_safety_extended)
add_test(NAME ConnectionStateMachineTest COMMAND test_connection_state_machine)
add_test(NAME FilterChainStateMachineTest COMMAND test_filter_chain_state_machine)

# Real IO integration tests
add_test(NAME EventLoopRealIoTest COMMAND test_event_loop_real_io)
add_test(NAME ConnectionManagerRealIoTest COMMAND test_connection_manager_real_io)
add_test(NAME ConnectionPoolPendingTimeoutTest COMMAND test_connection_pool_pending_timeout)
add_test(NAME EventHandlingTest COMMAND test_event_handling)

# Filter state machine tests
add_executable(test_http_codec_state_machine filter/test_http_codec_state_machine.cc)
target_link_libraries(test_http_codec_state_machine 
    gopher-mcp
    gopher-mcp-event
    gtest 
    gtest_main 
    gmock
    Threads::Threads
)
add_test(NAME HttpCodecStateMachineTest COMMAND test_http_codec_state_machine)

add_executable(test_http_codec_filter_simple filter/test_http_codec_filter_simple.cc)
target_link_libraries(test_http_codec_filter_simple 
    gopher-mcp
    gopher-mcp-event
    gtest 
    gtest_main 
    gmock
    Threads::Threads
)
add_test(NAME HttpCodecFilterSimpleTest COMMAND test_http_codec_filter_simple)

# Comprehensive test with real I/O
add_executable(test_http_codec_filter filter/test_http_codec_filter.cc)
target_link_libraries(test_http_codec_filter 
    gopher-mcp
    gopher-mcp-event
    gtest 
    gtest_main 
    gmock
    Threads::Threads
)
add_test(NAME HttpCodecFilterTest COMMAND test_http_codec_filter)

# HTTP Codec Filter Integration Test - removed (file was abandoned per user request)

# HTTP Routing Filter Test - Simple version
add_executable(test_http_routing_filter_simple filter/test_http_routing_filter_simple.cc)
target_link_libraries(test_http_routing_filter_simple 
    gopher-mcp
    gopher-mcp-event
    gtest 
    gtest_main 
    gmock
    Threads::Threads
)
add_test(NAME HttpRoutingFilterSimpleTest COMMAND test_http_routing_filter_simple)

# HTTP Routing Table Test - route targets, 405 + Allow, pass-through
add_executable(test_http_routing_table filter/test_http_routing_table.cc)
target_link_libraries(test_http_routing_table
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME HttpRoutingTableTest COMMAND test_http_routing_table)

# SSE Formatter Test - pure SSE wire formatting, literal byte assertions
add_executable(test_sse_formatter http/test_sse_formatter.cc)
target_link_libraries(test_sse_formatter
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME SseFormatterTest COMMAND test_sse_formatter)

# Response Writer Test - HTTP framing, chunked SSE, self round-trip
add_executable(test_response_writer http/test_response_writer.cc)
target_link_libraries(test_response_writer
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME ResponseWriterTest COMMAND test_response_writer)

# Response Stream Framing Test - wire-level framing of server responses
add_executable(test_response_stream_framing filter/test_response_stream_framing.cc)
target_link_libraries(test_response_stream_framing
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME ResponseStreamFramingTest COMMAND test_response_stream_framing)

# HTTP Codec Gate Test - holding back requests while a response streams
add_executable(test_http_codec_gate filter/test_http_codec_gate.cc)
target_link_libraries(test_http_codec_gate
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME HttpCodecGateTest COMMAND test_http_codec_gate)

# Streamable HTTP Filter Test - one answer per MCP endpoint request
add_executable(test_streamable_http_filter filter/test_streamable_http_filter.cc)
target_link_libraries(test_streamable_http_filter
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME StreamableHttpFilterTest COMMAND test_streamable_http_filter)

# HTTP Security Policy Test - which origins are served, and what comes back
add_executable(test_http_security_policy filter/test_http_security_policy.cc)
target_link_libraries(test_http_security_policy
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME HttpSecurityPolicyTest COMMAND test_http_security_policy)

# HTTP Security Filter Test - refusing a request before anything acts on it
add_executable(test_http_security_filter filter/test_http_security_filter.cc)
target_link_libraries(test_http_security_filter
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME HttpSecurityFilterTest COMMAND test_http_security_filter)

# Request Id Key Test - map key that keeps string and numeric ids distinct
add_executable(test_request_id_key core/test_request_id_key.cc)
target_link_libraries(test_request_id_key
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME RequestIdKeyTest COMMAND test_request_id_key)

# Request Exchange Test - per-request runtime that outlives its dispatch
add_executable(test_request_exchange transport/test_request_exchange.cc)
target_link_libraries(test_request_exchange
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME RequestExchangeTest COMMAND test_request_exchange)

# Exchange Registry Test - per-connection tracking and retention hand-off
add_executable(test_exchange_registry transport/test_exchange_registry.cc)
target_link_libraries(test_exchange_registry
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME ExchangeRegistryTest COMMAND test_exchange_registry)

# Streamable Session Manager Test - minting, expiry and cross-thread reach
add_executable(test_streamable_session_manager transport/test_streamable_session_manager.cc)
target_link_libraries(test_streamable_session_manager
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME StreamableSessionManagerTest COMMAND test_streamable_session_manager)

# Client Response Correlation Test - answers reaching the request that asked
add_executable(test_client_response_correlation server/test_client_response_correlation.cc)
target_link_libraries(test_client_response_correlation
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME ClientResponseCorrelationTest COMMAND test_client_response_correlation)

# Bind Address Test - which addresses a server agrees to listen on
add_executable(test_mcp_server_bind_address server/test_mcp_server_bind_address.cc)
target_link_libraries(test_mcp_server_bind_address
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME McpServerBindAddressTest COMMAND test_mcp_server_bind_address)

# HTTP Security Test - origin, preflight and CORS on the wire
add_executable(test_http_security integration/test_http_security.cc)
target_link_libraries(test_http_security
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME HttpSecurityTest COMMAND test_http_security)

# Streamed POST responses - chunked SSE framing on the MCP endpoint
add_executable(test_streamable_http_sse_response integration/test_streamable_http_sse_response.cc)
target_link_libraries(test_streamable_http_sse_response
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME StreamableHttpSseResponseTest COMMAND test_streamable_http_sse_response)

add_executable(test_sse_codec_state_machine filter/test_sse_codec_state_machine.cc)
target_link_libraries(test_sse_codec_state_machine
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME SseCodecStateMachineTest COMMAND test_sse_codec_state_machine)

add_executable(test_client_sse_state_machine filter/test_client_sse_state_machine.cc)
target_link_libraries(test_client_sse_state_machine
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME ClientSseStateMachineTest COMMAND test_client_sse_state_machine)

add_executable(test_server_connection_mode filter/test_server_connection_mode.cc)
target_link_libraries(test_server_connection_mode
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME ServerConnectionModeTest COMMAND test_server_connection_mode)

add_executable(test_sse_codec_filter filter/test_sse_codec_filter_simple.cc)
target_link_libraries(test_sse_codec_filter 
    gopher-mcp
    gopher-mcp-event
    gtest 
    gtest_main 
    gmock
    Threads::Threads
)
add_test(NAME SseCodecFilterTest COMMAND test_sse_codec_filter)

# Comprehensive SSE tests disabled due to compilation issues with abstract classes
# add_executable(test_sse_codec_filter_comprehensive filter/test_sse_codec_filter.cc)
# target_link_libraries(test_sse_codec_filter_comprehensive 
#     gopher-mcp
#     gopher-mcp-event
#     gtest 
#     gtest_main 
#     gmock
#     Threads::Threads
# )
# add_test(NAME SseCodecFilterComprehensiveTest COMMAND test_sse_codec_filter_comprehensive)

# MCP JSON-RPC Filter Tests
add_executable(test_json_rpc_protocol_filter filter/test_json_rpc_protocol_filter.cc)
target_link_libraries(test_json_rpc_protocol_filter 
    gopher-mcp
    gopher-mcp-event
    gtest 
    gtest_main 
    gmock
    Threads::Threads
)
add_test(NAME JsonRpcProtocolFilterTest COMMAND test_json_rpc_protocol_filter)

# MCP Protocol State Machine Tests
add_executable(test_mcp_protocol_state_machine protocol/test_mcp_protocol_state_machine.cc)
add_executable(test_header_sentinel protocol/test_header_sentinel.cc)
add_executable(test_designated_params protocol/test_designated_params.cc)
add_executable(test_mrtr protocol/test_mrtr.cc)
add_executable(test_request_state_sealer protocol/test_request_state_sealer.cc)
add_executable(test_elicitation protocol/test_elicitation.cc)
target_link_libraries(test_mcp_protocol_state_machine 
    gopher-mcp
    gopher-mcp-event
    gtest 
    gtest_main 
    gmock
    Threads::Threads
)
add_test(NAME McpProtocolStateMachineTest COMMAND test_mcp_protocol_state_machine)

target_link_libraries(test_header_sentinel
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME HeaderSentinelTest COMMAND test_header_sentinel)

target_link_libraries(test_designated_params
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME DesignatedParamsTest COMMAND test_designated_params)

target_link_libraries(test_mrtr
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)

target_link_libraries(test_request_state_sealer
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME MrtrTest COMMAND test_mrtr)
add_test(NAME RequestStateSealerTest COMMAND test_request_state_sealer)

target_link_libraries(test_elicitation
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME ElicitationTest COMMAND test_elicitation)

# Titles, icons and display metadata
add_executable(test_display_metadata json/test_display_metadata.cc)
target_link_libraries(test_display_metadata
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME DisplayMetadataTest COMMAND test_display_metadata)

# Stdio Filter Chain Factory Tests
add_executable(test_stdio_filter_chain_factory filter/test_stdio_filter_chain_factory.cc)
target_link_libraries(test_stdio_filter_chain_factory 
    gopher-mcp
    gopher-mcp-event
    gtest 
    gtest_main 
    gmock
    Threads::Threads
)
add_test(NAME StdioFilterChainFactoryTest COMMAND test_stdio_filter_chain_factory)

# JSON-RPC Filter Factory Tests
add_executable(test_json_rpc_filter_factory filter/test_json_rpc_filter_factory.cc)
target_link_libraries(test_json_rpc_filter_factory 
    gopher-mcp
    gopher-mcp-event
    gtest 
    gtest_main 
    gmock
    Threads::Threads
)
add_test(NAME JsonRpcFilterFactoryTest COMMAND test_json_rpc_filter_factory)

# HTTP SSE Filter Chain Factory Tests
add_executable(test_http_sse_filter_chain_factory filter/test_http_sse_filter_chain_factory.cc)
target_link_libraries(test_http_sse_filter_chain_factory 
    gopher-mcp
    gopher-mcp-event
    gtest 
    gtest_main 
    gmock
    Threads::Threads
)
add_test(NAME HttpSseFilterChainFactoryTest COMMAND test_http_sse_filter_chain_factory)

add_executable(test_sse_session_registry filter/test_sse_session_registry.cc)
target_link_libraries(test_sse_session_registry
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME SseSessionRegistryTest COMMAND test_sse_session_registry)

add_executable(test_sse_transport_round_trip integration/test_sse_transport_round_trip.cc)
target_link_libraries(test_sse_transport_round_trip
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME SseTransportRoundTripTest COMMAND test_sse_transport_round_trip)

add_executable(test_http_sse_filter_server_mode integration/test_http_sse_filter_server_mode.cc)
target_link_libraries(test_http_sse_filter_server_mode
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME ServerModeFilterTest COMMAND test_http_sse_filter_server_mode)

# A connection closed from inside its own read filters
add_executable(test_connection_close_while_reading integration/test_connection_close_while_reading.cc)
target_link_libraries(test_connection_close_while_reading
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME ConnectionCloseWhileReadingTest COMMAND test_connection_close_while_reading)

# Streamable HTTP POST Test - what the MCP endpoint puts on the wire
add_executable(test_streamable_http_post integration/test_streamable_http_post.cc)
target_link_libraries(test_streamable_http_post
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME StreamableHttpPostTest COMMAND test_streamable_http_post)

# Session identity as a client reads and echoes it
add_executable(test_streamable_http_sessions integration/test_streamable_http_sessions.cc)
target_link_libraries(test_streamable_http_sessions
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME StreamableHttpSessionsTest COMMAND test_streamable_http_sessions)

add_executable(test_http_session_response_isolation integration/test_http_session_response_isolation.cc)
target_link_libraries(test_http_session_response_isolation
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME HttpSessionResponseIsolationTest COMMAND test_http_session_response_isolation)

add_executable(test_modern_era_headers integration/test_modern_era_headers.cc)
target_link_libraries(test_modern_era_headers
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
add_test(NAME ModernEraHeadersTest COMMAND test_modern_era_headers)

add_executable(test_modern_era_mrtr integration/test_modern_era_mrtr.cc)
target_link_libraries(test_modern_era_mrtr
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
add_test(NAME ModernEraMrtrTest COMMAND test_modern_era_mrtr)

add_executable(test_modern_era_subscriptions
    integration/test_modern_era_subscriptions.cc)
target_link_libraries(test_modern_era_subscriptions
    gopher-mcp
    gopher-mcp-logging
    gtest
    gtest_main
    Threads::Threads
    fmt::fmt
)
add_test(NAME ModernEraSubscriptionsTest COMMAND test_modern_era_subscriptions)

# The standalone event stream and where an unsolicited message goes
add_executable(test_streamable_http_get_stream integration/test_streamable_http_get_stream.cc)
target_link_libraries(test_streamable_http_get_stream
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME StreamableHttpGetStreamTest COMMAND test_streamable_http_get_stream)

# Coming back to a stream that was lost, and what is owed on arrival
add_executable(test_streamable_http_resume integration/test_streamable_http_resume.cc)
target_link_libraries(test_streamable_http_resume
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME StreamableHttpResumeTest COMMAND test_streamable_http_resume)

add_executable(test_http_sse_filter_client_sse_sm integration/test_http_sse_filter_client_sse_sm.cc)
target_link_libraries(test_http_sse_filter_client_sse_sm
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME ClientSseSmFilterTest COMMAND test_http_sse_filter_client_sse_sm)

add_executable(test_mcp_client_initialize_routing integration/test_mcp_client_initialize_routing.cc)
target_link_libraries(test_mcp_client_initialize_routing
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME McpClientInitializeRoutingTest COMMAND test_mcp_client_initialize_routing)

add_executable(test_server_notification_delivery integration/test_server_notification_delivery.cc)
target_link_libraries(test_server_notification_delivery
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME ServerNotificationDeliveryTest COMMAND test_server_notification_delivery)

add_executable(test_client_answer_ownership integration/test_client_answer_ownership.cc)
target_link_libraries(test_client_answer_ownership
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME ClientAnswerOwnershipTest COMMAND test_client_answer_ownership)

add_executable(test_stdio_server_push integration/test_stdio_server_push.cc)
target_link_libraries(test_stdio_server_push
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME StdioServerPushTest COMMAND test_stdio_server_push)

add_executable(test_mcp_server_request_routing integration/test_mcp_server_request_routing.cc)
target_link_libraries(test_mcp_server_request_routing
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME McpServerRequestRoutingTest COMMAND test_mcp_server_request_routing)

add_executable(test_mcp_server_connection_lifecycle integration/test_mcp_server_connection_lifecycle.cc)
target_link_libraries(test_mcp_server_connection_lifecycle
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    gmock
    Threads::Threads
)
add_test(NAME McpServerConnectionLifecycleTest COMMAND test_mcp_server_connection_lifecycle)

add_executable(test_mcp_server_teardown integration/test_mcp_server_teardown.cc)
target_link_libraries(test_mcp_server_teardown
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME McpServerTeardownTest COMMAND test_mcp_server_teardown)

add_executable(test_mcp_server_deep_nesting integration/test_mcp_server_deep_nesting.cc)
target_link_libraries(test_mcp_server_deep_nesting
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME McpServerDeepNestingTest COMMAND test_mcp_server_deep_nesting)

add_executable(test_http_sse_filter_chain_mode filter/test_http_sse_filter_chain_mode.cc)
target_link_libraries(test_http_sse_filter_chain_mode
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME HttpSseFilterChainModeTest COMMAND test_http_sse_filter_chain_mode)

# MCP Initialize Request Tests (Section 3 & 4)
add_executable(test_mcp_initialize_request client/test_mcp_initialize_request.cc)
target_link_libraries(test_mcp_initialize_request
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME McpInitializeRequestTest COMMAND test_mcp_initialize_request)

# HTTP Headers Compatibility Tests (Section 5)
add_executable(test_http_headers_compatibility filter/test_http_headers_compatibility.cc)
target_link_libraries(test_http_headers_compatibility
    gopher-mcp
    gopher-mcp-event
    gtest
    gtest_main
    Threads::Threads
)
add_test(NAME HttpHeadersCompatibilityTest COMMAND test_http_headers_compatibility)

# Set test properties
set_tests_properties(VariantTest PROPERTIES
    TIMEOUT 60
)

# Custom target to run tests with output
add_custom_target(run_tests
    COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure -C $<CONFIG>
    DEPENDS test_variant test_variant_extensive test_variant_advanced 
            test_optional test_optional_extensive test_optional_advanced
            test_mcp_type_helpers test_mcp_types test_compat
            test_buffer test_template_serialization test_event_loop
            test_io_socket_handle test_address test_socket
            test_socket_interface test_socket_option test_transport_socket
            test_filter test_connection_impl test_listener_impl
            test_connection_manager_impl test_stream_info_impl
            test_stdio_transport_socket test_http_sse_transport_socket
            test_gopher_mcp_connection_manager test_builders
            test_event_loop_real_io test_connection_manager_real_io
            test_http_codec_state_machine test_sse_codec_state_machine
            test_client_sse_state_machine test_server_connection_mode
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    COMMENT "Running tests..."
)

# ============================================================================
# Logging Framework Tests
# ============================================================================

# Configuration tests
add_executable(test_config_merge config/test_config_merge.cc)
add_executable(test_parse_error config/test_parse_error.cc)
add_executable(test_server_types config/test_server_types.cc)
add_executable(test_types config/test_types.cc)
add_executable(test_units config/test_units.cc)
add_executable(test_validation_policy config/test_validation_policy.cc)
add_executable(test_file_config_source config/test_file_config_source.cc)
add_executable(test_file_config_source_enhanced config/test_file_config_source_enhanced.cc)
add_executable(test_file_source_interface config/test_file_source_interface.cc)
add_executable(test_file_source_yaml_env_includes config/test_file_source_yaml_env_includes.cc)
add_executable(test_merge_and_validate config/test_merge_and_validate.cc)
add_executable(test_search_precedence config/test_search_precedence.cc)
add_executable(test_merge_semantics config/test_merge_semantics.cc)
add_executable(test_predicates config/test_predicates.cc)
add_executable(test_streamable_http_config config/test_streamable_http_config.cc)

# Logging tests
add_executable(test_bloom_filter logging/test_bloom_filter.cc)
add_executable(test_log_level logging/test_log_level.cc)
add_executable(test_log_sink logging/test_log_sink.cc)
add_executable(test_logger logging/test_logger.cc)
add_executable(test_logger_registry logging/test_logger_registry.cc)

# Link configuration test libraries
target_link_libraries(test_config_merge
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_parse_error
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_server_types
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_types
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_units
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_validation_policy
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_file_config_source
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
    $<$<TARGET_EXISTS:gopher-mcp-logging>:gopher-mcp-logging>
    $<$<AND:$<NOT:$<TARGET_EXISTS:gopher-mcp-logging>>,$<TARGET_EXISTS:gopher-mcp-logging-static>>:gopher-mcp-logging-static>
)

target_link_libraries(test_file_config_source_enhanced
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
    $<$<TARGET_EXISTS:gopher-mcp-logging>:gopher-mcp-logging>
    $<$<AND:$<NOT:$<TARGET_EXISTS:gopher-mcp-logging>>,$<TARGET_EXISTS:gopher-mcp-logging-static>>:gopher-mcp-logging-static>
)

target_link_libraries(test_file_source_interface
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
    $<$<TARGET_EXISTS:gopher-mcp-logging>:gopher-mcp-logging>
    $<$<AND:$<NOT:$<TARGET_EXISTS:gopher-mcp-logging>>,$<TARGET_EXISTS:gopher-mcp-logging-static>>:gopher-mcp-logging-static>
)

target_link_libraries(test_file_source_yaml_env_includes
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
)

target_link_libraries(test_merge_and_validate
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
    $<$<TARGET_EXISTS:gopher-mcp-logging>:gopher-mcp-logging>
    $<$<AND:$<NOT:$<TARGET_EXISTS:gopher-mcp-logging>>,$<TARGET_EXISTS:gopher-mcp-logging-static>>:gopher-mcp-logging-static>
)

target_link_libraries(test_search_precedence
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
    $<$<TARGET_EXISTS:gopher-mcp-logging>:gopher-mcp-logging>
    $<$<AND:$<NOT:$<TARGET_EXISTS:gopher-mcp-logging>>,$<TARGET_EXISTS:gopher-mcp-logging-static>>:gopher-mcp-logging-static>
)

target_link_libraries(test_units
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
    $<$<TARGET_EXISTS:gopher-mcp-logging>:gopher-mcp-logging>
    $<$<AND:$<NOT:$<TARGET_EXISTS:gopher-mcp-logging>>,$<TARGET_EXISTS:gopher-mcp-logging-static>>:gopher-mcp-logging-static>
)

target_link_libraries(test_merge_semantics
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
    $<$<TARGET_EXISTS:gopher-mcp-logging>:gopher-mcp-logging>
    $<$<AND:$<NOT:$<TARGET_EXISTS:gopher-mcp-logging>>,$<TARGET_EXISTS:gopher-mcp-logging-static>>:gopher-mcp-logging-static>
)

target_link_libraries(test_predicates
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
    $<$<TARGET_EXISTS:gopher-mcp-logging>:gopher-mcp-logging>
    $<$<AND:$<NOT:$<TARGET_EXISTS:gopher-mcp-logging>>,$<TARGET_EXISTS:gopher-mcp-logging-static>>:gopher-mcp-logging-static>
)

target_link_libraries(test_streamable_http_config
    gopher-mcp
    gtest
    gtest_main
    Threads::Threads
    nlohmann_json::nlohmann_json
    $<$<TARGET_EXISTS:gopher-mcp-logging>:gopher-mcp-logging>
    $<$<AND:$<NOT:$<TARGET_EXISTS:gopher-mcp-logging>>,$<TARGET_EXISTS:gopher-mcp-logging-static>>:gopher-mcp-logging-static>
)

# Link logging test libraries
target_link_libraries(test_bloom_filter
    gopher-mcp-logging-static
    fmt::fmt
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_log_level
    gopher-mcp-logging-static
    fmt::fmt
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_log_sink
    gopher-mcp-logging-static
    fmt::fmt
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_logger
    gopher-mcp-logging-static
    fmt::fmt
    gtest
    gmock
    gtest_main
    Threads::Threads
)

target_link_libraries(test_logger_registry
    gopher-mcp-logging-static
    fmt::fmt
    gtest
    gmock
    gtest_main
    Threads::Threads
)

# Add configuration tests to CTest
add_test(NAME ConfigMergeTest COMMAND test_config_merge)
add_test(NAME ParseErrorTest COMMAND test_parse_error)
add_test(NAME ServerTypesTest COMMAND test_server_types)
add_test(NAME TypesTest COMMAND test_types)
add_test(NAME UnitsTest COMMAND test_units)
add_test(NAME ValidationPolicyTest COMMAND test_validation_policy)
# TODO: Fix FileConfigSourceTest - test hangs during execution
# add_test(NAME FileConfigSourceTest COMMAND test_file_config_source)
add_test(NAME FileConfigSourceEnhancedTest COMMAND test_file_config_source_enhanced)
add_test(NAME FileSourceInterfaceTest COMMAND test_file_source_interface)
add_test(NAME FileSourceYamlEnvIncludesTest COMMAND test_file_source_yaml_env_includes)
add_test(NAME MergeAndValidateTest COMMAND test_merge_and_validate)
add_test(NAME SearchPrecedenceTest COMMAND test_search_precedence)
add_test(NAME MergeSemanticsTest COMMAND test_merge_semantics)
add_test(NAME StreamableHttpConfigTest COMMAND test_streamable_http_config)

# Add logging tests to CTest
add_test(NAME test_bloom_filter COMMAND test_bloom_filter)
add_test(NAME test_log_level COMMAND test_log_level)
add_test(NAME test_log_sink COMMAND test_log_sink)
add_test(NAME test_logger COMMAND test_logger)
add_test(NAME test_logger_registry COMMAND test_logger_registry)
