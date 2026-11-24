-- AIMS schema snapshot, SQLite dialect, generated from SQLAlchemy metadata
-- Equivalent to Alembic chain head 017 (create_all at that revision).
-- C++ migration runner applies this when alembic_version is absent, then stamps 017.

CREATE TABLE acquisition_events (
	id INTEGER NOT NULL, 
	tag_id INTEGER, 
	connection_id INTEGER, 
	event_time DATETIME NOT NULL, 
	received_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	raw_value VARCHAR(255), 
	engineering_value NUMERIC(20, 8), 
	quality_code VARCHAR(30) NOT NULL, 
	source_timestamp DATETIME, 
	sequence_number INTEGER, 
	payload JSON, 
	error TEXT, 
	PRIMARY KEY (id), 
	FOREIGN KEY(tag_id) REFERENCES device_tags (id) ON DELETE SET NULL, 
	FOREIGN KEY(connection_id) REFERENCES communication_connections (id) ON DELETE SET NULL
);
CREATE INDEX idx_acq_event_tag_time ON acquisition_events (tag_id, event_time);

CREATE TABLE ai_chat_messages (
	id INTEGER NOT NULL, 
	session_id INTEGER NOT NULL, 
	role VARCHAR(20) NOT NULL, 
	content TEXT NOT NULL, 
	sources JSON, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(session_id) REFERENCES ai_chat_sessions (id) ON DELETE CASCADE
);

CREATE TABLE ai_chat_sessions (
	id INTEGER NOT NULL, 
	user_id INTEGER, 
	title VARCHAR(200), 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(user_id) REFERENCES users (id)
);

CREATE TABLE ai_core_packs (
	id INTEGER NOT NULL, 
	core_id VARCHAR(100) NOT NULL, 
	name VARCHAR(200), 
	kind VARCHAR(20), 
	license VARCHAR(50), 
	homepage VARCHAR(500), 
	filename VARCHAR(200), 
	purpose TEXT, 
	source_url VARCHAR(500), 
	content_json JSON, 
	content_text TEXT, 
	size_bytes INTEGER, 
	downloaded_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	storage VARCHAR(10), 
	file_path VARCHAR(500), 
	sha256 VARCHAR(64), 
	PRIMARY KEY (id), 
	UNIQUE (core_id)
);

CREATE TABLE ai_diagnoses (
	id INTEGER NOT NULL, 
	device_id INTEGER NOT NULL, 
	component_name VARCHAR(100), 
	symptom VARCHAR(50), 
	diagnosis TEXT, 
	confidence NUMERIC(5, 2), 
	recommendation TEXT, 
	requested_by INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	alarm_id INTEGER, 
	source VARCHAR(20), 
	evidence JSON, 
	model_version VARCHAR(50), 
	rule_pack_version VARCHAR(50), 
	confirm_status VARCHAR(20), 
	confirmed_by VARCHAR(100), 
	confirmed_cause TEXT, 
	repair_verification_result TEXT, 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE, 
	FOREIGN KEY(requested_by) REFERENCES users (id), 
	FOREIGN KEY(alarm_id) REFERENCES alarms (id) ON DELETE SET NULL
);

CREATE TABLE ai_diagnosis_feedback (
	id INTEGER NOT NULL, 
	diagnosis_id INTEGER NOT NULL, 
	work_order_id INTEGER, 
	maintenance_record_id INTEGER, 
	verdict VARCHAR(20) NOT NULL, 
	outcome VARCHAR(20), 
	actual_root_cause TEXT, 
	actual_action TEXT, 
	knowledge_document_id INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	rated_at DATETIME, 
	PRIMARY KEY (id), 
	FOREIGN KEY(diagnosis_id) REFERENCES ai_diagnoses (id) ON DELETE CASCADE, 
	FOREIGN KEY(work_order_id) REFERENCES work_orders (id) ON DELETE SET NULL, 
	FOREIGN KEY(maintenance_record_id) REFERENCES maintenance_records (id) ON DELETE SET NULL, 
	FOREIGN KEY(knowledge_document_id) REFERENCES knowledge_documents (id) ON DELETE SET NULL
);
CREATE INDEX ix_ai_diagnosis_feedback_diagnosis ON ai_diagnosis_feedback (diagnosis_id);

CREATE TABLE ai_feedback (
	id INTEGER NOT NULL, 
	diagnosis_id INTEGER, 
	work_order_id INTEGER, 
	outcome VARCHAR(40) NOT NULL, 
	root_cause VARCHAR(255), 
	corrective_action TEXT, 
	evidence JSON, 
	verified_by INTEGER, 
	verified_at DATETIME, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(diagnosis_id) REFERENCES ai_diagnoses (id) ON DELETE SET NULL, 
	FOREIGN KEY(work_order_id) REFERENCES work_orders (id) ON DELETE SET NULL, 
	FOREIGN KEY(verified_by) REFERENCES users (id) ON DELETE SET NULL
);

CREATE TABLE ai_health_scores (
	id INTEGER NOT NULL, 
	device_id INTEGER NOT NULL, 
	score NUMERIC(5, 2) NOT NULL, 
	factors JSON, 
	computed_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE
);

CREATE TABLE ai_model_versions (
	id INTEGER NOT NULL, 
	model_key VARCHAR(100) NOT NULL, 
	version VARCHAR(50) NOT NULL, 
	task VARCHAR(60) NOT NULL, 
	artifact_path VARCHAR(500), 
	sha256 VARCHAR(64), 
	metrics JSON, 
	status VARCHAR(20) NOT NULL, 
	deployed BOOLEAN NOT NULL, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id)
);
CREATE UNIQUE INDEX uq_ai_model_version ON ai_model_versions (model_key, version);

CREATE TABLE ai_predictions (
	id INTEGER NOT NULL, 
	device_id INTEGER NOT NULL, 
	component_name VARCHAR(100), 
	horizon_hours INTEGER NOT NULL, 
	predicted_values JSON, 
	model_name VARCHAR(100), 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE
);

CREATE TABLE alarm_rules (
	id INTEGER NOT NULL, 
	device_id INTEGER, 
	component_name VARCHAR(100), 
	rule_type VARCHAR(30) NOT NULL, 
	low_limit NUMERIC(12, 4), 
	high_limit NUMERIC(12, 4), 
	severity VARCHAR(20) NOT NULL, 
	is_enabled BOOLEAN NOT NULL, 
	deadband NUMERIC(12, 4) NOT NULL, 
	delay_seconds INTEGER NOT NULL, 
	chatter_window_seconds INTEGER NOT NULL, 
	chatter_limit INTEGER NOT NULL, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE
);

CREATE TABLE alarm_shelves (
	id INTEGER NOT NULL, 
	rule_id INTEGER, 
	component_name VARCHAR(100), 
	reason TEXT, 
	expires_at DATETIME, 
	created_by INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(rule_id) REFERENCES alarm_rules (id) ON DELETE CASCADE, 
	FOREIGN KEY(created_by) REFERENCES users (id)
);
CREATE INDEX idx_alarm_shelves_rule ON alarm_shelves (rule_id);

CREATE TABLE alarms (
	id INTEGER NOT NULL, 
	device_id INTEGER NOT NULL, 
	rule_id INTEGER, 
	component_name VARCHAR(100), 
	alarm_type VARCHAR(20) DEFAULT 'process' NOT NULL, 
	severity VARCHAR(20) NOT NULL, 
	message TEXT NOT NULL, 
	value NUMERIC(12, 4), 
	status VARCHAR(20) NOT NULL, 
	acknowledged_by INTEGER, 
	acknowledged_at DATETIME, 
	resolved_at DATETIME, 
	resolved_by INTEGER, 
	resolution TEXT, 
	triggered_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE, 
	FOREIGN KEY(rule_id) REFERENCES alarm_rules (id), 
	FOREIGN KEY(acknowledged_by) REFERENCES users (id), 
	FOREIGN KEY(resolved_by) REFERENCES users (id)
);
CREATE INDEX idx_alarms_triggered_at ON alarms (triggered_at);
CREATE INDEX idx_alarms_device_status ON alarms (device_id, status);

CREATE TABLE asset_documents (
	id INTEGER NOT NULL, 
	asset_id INTEGER NOT NULL, 
	doc_name VARCHAR(255) NOT NULL, 
	doc_type VARCHAR(30), 
	file_path VARCHAR(500), 
	uploaded_by INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(asset_id) REFERENCES assets (id) ON DELETE CASCADE, 
	FOREIGN KEY(uploaded_by) REFERENCES users (id)
);

CREATE TABLE assets (
	id INTEGER NOT NULL, 
	asset_code VARCHAR(50) NOT NULL, 
	device_id INTEGER, 
	name VARCHAR(150) NOT NULL, 
	category VARCHAR(50), 
	purchase_date DATE, 
	purchase_value NUMERIC(14, 2), 
	depreciation_years INTEGER, 
	current_value NUMERIC(14, 2), 
	status VARCHAR(20), 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	UNIQUE (asset_code), 
	FOREIGN KEY(device_id) REFERENCES devices (id)
);

CREATE TABLE audit_logs (
	id INTEGER NOT NULL, 
	user_id INTEGER, 
	action VARCHAR(100) NOT NULL, 
	entity VARCHAR(100), 
	entity_id VARCHAR(50), 
	detail JSON, 
	ip_address VARCHAR(64), 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(user_id) REFERENCES users (id) ON DELETE SET NULL
);
CREATE INDEX idx_audit_created ON audit_logs (created_at);
CREATE INDEX idx_audit_user_action ON audit_logs (user_id, action);

CREATE TABLE background_task_executions (
	id INTEGER NOT NULL, 
	task_id VARCHAR(64) NOT NULL, 
	idempotency_key VARCHAR(128) NOT NULL, 
	task_name VARCHAR(64) NOT NULL, 
	status VARCHAR(24) NOT NULL, 
	retry_count INTEGER NOT NULL, 
	max_retries INTEGER NOT NULL, 
	timeout_sec INTEGER NOT NULL, 
	execution_host VARCHAR(128) NOT NULL, 
	parameters JSON, 
	error_message TEXT, 
	start_time DATETIME, 
	end_time DATETIME, 
	duration_ms INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id)
);
CREATE UNIQUE INDEX ix_background_task_executions_task_id ON background_task_executions (task_id);
CREATE INDEX ix_background_task_executions_idempotency_key ON background_task_executions (idempotency_key);
CREATE INDEX idx_bg_task_idempotency ON background_task_executions (idempotency_key, status);
CREATE INDEX ix_background_task_executions_status ON background_task_executions (status);
CREATE INDEX idx_bg_task_name_status ON background_task_executions (task_name, status);
CREATE INDEX ix_background_task_executions_task_name ON background_task_executions (task_name);

CREATE TABLE communication_connections (
	id INTEGER NOT NULL, 
	gateway_id INTEGER NOT NULL, 
	name VARCHAR(120) NOT NULL, 
	protocol VARCHAR(40) NOT NULL, 
	endpoint VARCHAR(255), 
	port INTEGER, 
	enabled BOOLEAN NOT NULL, 
	status VARCHAR(20) NOT NULL, 
	config JSON, 
	last_error TEXT, 
	last_connected_at DATETIME, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(gateway_id) REFERENCES gateways (id) ON DELETE CASCADE
);
CREATE INDEX idx_comm_conn_gateway ON communication_connections (gateway_id);

CREATE TABLE dashboard_snapshots (
	id INTEGER NOT NULL, 
	total_devices INTEGER NOT NULL, 
	online_devices INTEGER NOT NULL, 
	alarms_today INTEGER NOT NULL, 
	faults INTEGER NOT NULL, 
	open_work_orders INTEGER NOT NULL, 
	snapshot_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id)
);

CREATE TABLE data_analysis_datasets (
	id INTEGER NOT NULL, 
	name VARCHAR(200) NOT NULL, 
	source_import_id INTEGER, 
	x_field VARCHAR(100), 
	y_fields JSON, 
	filters JSON, 
	created_by INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(source_import_id) REFERENCES measurement_imports (id), 
	FOREIGN KEY(created_by) REFERENCES users (id)
);

CREATE TABLE data_continuity_gaps (
	id INTEGER NOT NULL, 
	database_id INTEGER, 
	device_id INTEGER NOT NULL, 
	component_name VARCHAR(100) NOT NULL, 
	gap_start DATETIME NOT NULL, 
	gap_end DATETIME NOT NULL, 
	gap_minutes FLOAT NOT NULL, 
	severity VARCHAR(20) NOT NULL, 
	alarm_id INTEGER, 
	resolved BOOLEAN NOT NULL, 
	detected_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(database_id) REFERENCES external_databases (id) ON DELETE CASCADE, 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE, 
	FOREIGN KEY(alarm_id) REFERENCES alarms (id) ON DELETE SET NULL
);
CREATE INDEX idx_data_continuity_gaps_database ON data_continuity_gaps (database_id);
CREATE INDEX idx_data_continuity_gaps_device ON data_continuity_gaps (device_id, component_name);

CREATE TABLE data_quality_events (
	id INTEGER NOT NULL, 
	measurement_time DATETIME NOT NULL, 
	device_id INTEGER NOT NULL, 
	component_name VARCHAR(100) NOT NULL, 
	quality_code VARCHAR(30) NOT NULL, 
	rule_code VARCHAR(60) NOT NULL, 
	severity VARCHAR(20) NOT NULL, 
	details JSON, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE
);
CREATE INDEX idx_quality_device_time ON data_quality_events (device_id, measurement_time);

CREATE TABLE device_calibration_records (
	id INTEGER NOT NULL, 
	device_id INTEGER NOT NULL, 
	component_name VARCHAR(100), 
	calibrated_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	calibration_gas VARCHAR(100), 
	result VARCHAR(20), 
	deviation NUMERIC(10, 4), 
	operator VARCHAR(100), 
	notes TEXT, 
	gas_batch VARCHAR(100), 
	gas_concentration NUMERIC(12, 4), 
	gas_expires_at DATE, 
	deviation_before NUMERIC(10, 4), 
	deviation_after NUMERIC(10, 4), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE
);

CREATE TABLE device_components (
	id INTEGER NOT NULL, 
	device_id INTEGER NOT NULL, 
	component_name VARCHAR(100) NOT NULL, 
	unit VARCHAR(20) NOT NULL, 
	is_major BOOLEAN NOT NULL, 
	low_limit NUMERIC(12, 4), 
	high_limit NUMERIC(12, 4), 
	gateway_id INTEGER, 
	tag_address VARCHAR(100), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE, 
	FOREIGN KEY(gateway_id) REFERENCES gateways (id) ON DELETE SET NULL
);

CREATE TABLE device_models (
	id INTEGER NOT NULL, 
	model_name VARCHAR(100) NOT NULL, 
	manufacturer VARCHAR(100), 
	analyzer_type VARCHAR(50), 
	description TEXT, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id)
);

CREATE TABLE device_tags (
	id INTEGER NOT NULL, 
	device_id INTEGER NOT NULL, 
	tag_code VARCHAR(100) NOT NULL, 
	name VARCHAR(150) NOT NULL, 
	data_type VARCHAR(30) NOT NULL, 
	unit VARCHAR(30), 
	description TEXT, 
	min_value NUMERIC(18, 6), 
	max_value NUMERIC(18, 6), 
	enabled BOOLEAN NOT NULL, 
	metadata_json JSON, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE
);
CREATE UNIQUE INDEX uq_device_tags_device_code ON device_tags (device_id, tag_code);

CREATE TABLE devices (
	id INTEGER NOT NULL, 
	device_code VARCHAR(50) NOT NULL, 
	name VARCHAR(150) NOT NULL, 
	model_id INTEGER, 
	protocol VARCHAR(30) NOT NULL, 
	location VARCHAR(200), 
	status VARCHAR(20) NOT NULL, 
	health_score NUMERIC(5, 2) NOT NULL, 
	ip_address VARCHAR(64), 
	installed_at DATE, 
	next_due DATE, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	updated_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	UNIQUE (device_code), 
	FOREIGN KEY(model_id) REFERENCES device_models (id)
);
CREATE INDEX idx_devices_status ON devices (status);

CREATE TABLE external_databases (
	id INTEGER NOT NULL, 
	source_id INTEGER NOT NULL, 
	name VARCHAR(150) NOT NULL, 
	list_url VARCHAR(500) NOT NULL, 
	download_selector VARCHAR(300) NOT NULL, 
	pre_download_steps JSON, 
	data_format VARCHAR(10) NOT NULL, 
	device_code_column VARCHAR(100), 
	component_column VARCHAR(100), 
	time_column VARCHAR(100), 
	value_column VARCHAR(100), 
	default_device_code VARCHAR(50), 
	default_component_name VARCHAR(100), 
	auto_refresh_enabled BOOLEAN NOT NULL, 
	refresh_interval_minutes INTEGER, 
	expected_interval_minutes INTEGER NOT NULL, 
	is_enabled BOOLEAN NOT NULL, 
	last_synced_at DATETIME, 
	last_status VARCHAR(20) NOT NULL, 
	last_error TEXT, 
	last_rows_imported INTEGER NOT NULL, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(source_id) REFERENCES external_sources (id) ON DELETE CASCADE
);
CREATE INDEX idx_external_databases_source ON external_databases (source_id);

CREATE TABLE external_sources (
	id INTEGER NOT NULL, 
	name VARCHAR(150) NOT NULL, 
	base_url VARCHAR(500) NOT NULL, 
	login_url VARCHAR(500) NOT NULL, 
	username VARCHAR(200) NOT NULL, 
	password_encrypted TEXT NOT NULL, 
	username_selector VARCHAR(300) NOT NULL, 
	password_selector VARCHAR(300) NOT NULL, 
	submit_selector VARCHAR(300) NOT NULL, 
	login_success_selector VARCHAR(300), 
	is_enabled BOOLEAN NOT NULL, 
	status VARCHAR(20) NOT NULL, 
	last_login_at DATETIME, 
	last_error TEXT, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	updated_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id)
);

CREATE TABLE external_sync_logs (
	id INTEGER NOT NULL, 
	database_id INTEGER NOT NULL, 
	triggered_by VARCHAR(20) NOT NULL, 
	status VARCHAR(20) NOT NULL, 
	file_name VARCHAR(255), 
	rows_downloaded INTEGER NOT NULL, 
	rows_imported INTEGER NOT NULL, 
	gaps_found INTEGER NOT NULL, 
	error_message TEXT, 
	started_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	finished_at DATETIME, 
	PRIMARY KEY (id), 
	FOREIGN KEY(database_id) REFERENCES external_databases (id) ON DELETE CASCADE
);
CREATE INDEX idx_external_sync_logs_database ON external_sync_logs (database_id, started_at);

CREATE TABLE gateway_devices (
	gateway_id INTEGER NOT NULL, 
	device_id INTEGER NOT NULL, 
	PRIMARY KEY (gateway_id, device_id), 
	FOREIGN KEY(gateway_id) REFERENCES gateways (id) ON DELETE CASCADE, 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE
);

CREATE TABLE gateway_ingest_log (
	id INTEGER NOT NULL, 
	gateway_id INTEGER NOT NULL, 
	received_at DATETIME NOT NULL, 
	points_received INTEGER NOT NULL, 
	accepted INTEGER NOT NULL, 
	duplicates_skipped INTEGER NOT NULL, 
	unmapped INTEGER NOT NULL, 
	oldest_point_time DATETIME, 
	newest_point_time DATETIME, 
	is_backfill BOOLEAN NOT NULL, 
	PRIMARY KEY (id), 
	FOREIGN KEY(gateway_id) REFERENCES gateways (id) ON DELETE CASCADE
);
CREATE INDEX idx_ingestlog_gw_time ON gateway_ingest_log (gateway_id, received_at);

CREATE TABLE gateways (
	id INTEGER NOT NULL, 
	gateway_code VARCHAR(50) NOT NULL, 
	name VARCHAR(150) NOT NULL, 
	ip_address VARCHAR(64), 
	port INTEGER, 
	protocol VARCHAR(30), 
	ingest_secret_hash VARCHAR(128), 
	status VARCHAR(20) NOT NULL, 
	last_heartbeat DATETIME, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	UNIQUE (gateway_code)
);

CREATE TABLE import_validations (
	id INTEGER NOT NULL, 
	import_id INTEGER NOT NULL, 
	status VARCHAR(20) NOT NULL, 
	summary JSON NOT NULL, 
	mapping JSON, 
	issues JSON, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(import_id) REFERENCES measurement_imports (id) ON DELETE CASCADE
);

CREATE TABLE knowledge_chunks (
	id INTEGER NOT NULL, 
	document_id INTEGER NOT NULL, 
	chunk_index INTEGER NOT NULL, 
	content TEXT NOT NULL, 
	embedding JSON, 
	device_family VARCHAR(64), 
	device_model VARCHAR(64), 
	component VARCHAR(64), 
	alarm_code VARCHAR(64), 
	fault_type VARCHAR(64), 
	symptom TEXT, 
	cause TEXT, 
	solution TEXT, 
	document_source VARCHAR(128), 
	document_version VARCHAR(32) DEFAULT '1.0', 
	applicable_condition VARCHAR(256), 
	authority_weight FLOAT DEFAULT '1.0' NOT NULL, 
	is_active INTEGER DEFAULT '1' NOT NULL, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(document_id) REFERENCES knowledge_documents (id) ON DELETE CASCADE
);
CREATE INDEX idx_kchunk_active ON knowledge_chunks (is_active);
CREATE INDEX ix_knowledge_chunks_device_family ON knowledge_chunks (device_family);
CREATE INDEX ix_knowledge_chunks_component ON knowledge_chunks (component);
CREATE INDEX ix_knowledge_chunks_alarm_code ON knowledge_chunks (alarm_code);
CREATE INDEX idx_kchunk_meta ON knowledge_chunks (device_model, alarm_code, component);
CREATE INDEX ix_knowledge_chunks_device_model ON knowledge_chunks (device_model);

CREATE TABLE knowledge_documents (
	id INTEGER NOT NULL, 
	title VARCHAR(255) NOT NULL, 
	doc_type VARCHAR(30), 
	file_path VARCHAR(500), 
	device_model_id INTEGER, 
	uploaded_by INTEGER, 
	status VARCHAR(20), 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_model_id) REFERENCES device_models (id), 
	FOREIGN KEY(uploaded_by) REFERENCES users (id)
);

CREATE TABLE lab_ai_certifications (
	id INTEGER NOT NULL, 
	device_id INTEGER NOT NULL, 
	component_name VARCHAR(100) NOT NULL, 
	status VARCHAR(20) NOT NULL, 
	score NUMERIC(5, 1), 
	window_minutes INTEGER NOT NULL, 
	sample_count INTEGER NOT NULL, 
	pair_count INTEGER NOT NULL, 
	r_squared NUMERIC(8, 6), 
	slope NUMERIC(14, 6), 
	intercept NUMERIC(14, 6), 
	bias_pct NUMERIC(12, 4), 
	mape_pct NUMERIC(12, 4), 
	criteria JSON, 
	checks JSON, 
	stats JSON, 
	narrative TEXT, 
	generated_by VARCHAR(20), 
	certified_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	valid_until DATETIME, 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE
);
CREATE INDEX ix_lab_ai_certifications_device_component ON lab_ai_certifications (device_id, component_name);

CREATE TABLE lab_correlation_results (
	id INTEGER NOT NULL, 
	device_id INTEGER, 
	component_name VARCHAR(100), 
	sample_count INTEGER NOT NULL, 
	r_squared NUMERIC(6, 4), 
	slope NUMERIC(12, 6), 
	intercept NUMERIC(12, 6), 
	mean_deviation NUMERIC(12, 6), 
	computed_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id)
);

CREATE TABLE lab_samples (
	id INTEGER NOT NULL, 
	device_id INTEGER, 
	component_name VARCHAR(100), 
	sample_no VARCHAR(50), 
	lab_value NUMERIC(14, 6), 
	online_value NUMERIC(14, 6), 
	sampled_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	created_by INTEGER, 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id), 
	FOREIGN KEY(created_by) REFERENCES users (id)
);

CREATE TABLE login_failures (
	id INTEGER NOT NULL, 
	username VARCHAR(100) NOT NULL, 
	ip_address VARCHAR(64), 
	created_at DATETIME NOT NULL, 
	PRIMARY KEY (id)
);
CREATE INDEX idx_login_failures_ip_time ON login_failures (ip_address, created_at);
CREATE INDEX idx_login_failures_user_time ON login_failures (username, created_at);

CREATE TABLE maintenance_records (
	id INTEGER NOT NULL, 
	work_order_id INTEGER, 
	device_id INTEGER, 
	action_taken TEXT, 
	parts_used TEXT, 
	cost NUMERIC(12, 2), 
	performed_by INTEGER, 
	performed_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	outcome VARCHAR(20), 
	root_cause TEXT, 
	PRIMARY KEY (id), 
	FOREIGN KEY(work_order_id) REFERENCES work_orders (id) ON DELETE CASCADE, 
	FOREIGN KEY(device_id) REFERENCES devices (id), 
	FOREIGN KEY(performed_by) REFERENCES users (id)
);

CREATE TABLE maintenance_sop (
	id INTEGER NOT NULL, 
	device_model_id INTEGER, 
	sop_type VARCHAR(30) NOT NULL, 
	title VARCHAR(200) NOT NULL, 
	content TEXT NOT NULL, 
	version VARCHAR(20), 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_model_id) REFERENCES device_models (id)
);

CREATE TABLE maintenance_windows (
	id INTEGER NOT NULL, 
	device_id INTEGER, 
	component_name VARCHAR(100), 
	starts_at DATETIME NOT NULL, 
	ends_at DATETIME NOT NULL, 
	reason TEXT, 
	kind VARCHAR(20) NOT NULL, 
	ended_at DATETIME, 
	suppressed_breaches INTEGER NOT NULL, 
	work_order_id INTEGER, 
	created_by INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE, 
	FOREIGN KEY(work_order_id) REFERENCES work_orders (id) ON DELETE SET NULL, 
	FOREIGN KEY(created_by) REFERENCES users (id)
);
CREATE INDEX idx_mwin_device_time ON maintenance_windows (device_id, starts_at, ends_at);
CREATE INDEX idx_maintenance_windows_device ON maintenance_windows (device_id);

CREATE TABLE measurement_imports (
	id INTEGER NOT NULL, 
	file_name VARCHAR(255) NOT NULL, 
	device_id INTEGER, 
	row_count INTEGER NOT NULL, 
	column_count INTEGER NOT NULL, 
	status VARCHAR(20) NOT NULL, 
	source VARCHAR(20) DEFAULT 'local' NOT NULL, 
	external_database_id INTEGER, 
	uploaded_by INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id), 
	FOREIGN KEY(external_database_id) REFERENCES external_databases (id) ON DELETE SET NULL, 
	FOREIGN KEY(uploaded_by) REFERENCES users (id)
);

CREATE TABLE measurements (
	time DATETIME NOT NULL, 
	device_id INTEGER NOT NULL, 
	component_name VARCHAR(100) NOT NULL, 
	value FLOAT NOT NULL, 
	quality VARCHAR(20) NOT NULL, 
	import_id INTEGER, 
	PRIMARY KEY (time, device_id, component_name), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE CASCADE, 
	FOREIGN KEY(import_id) REFERENCES measurement_imports (id)
);
CREATE INDEX idx_measurements_component ON measurements (component_name);
CREATE INDEX idx_measurements_device_time ON measurements (device_id, time);

CREATE TABLE notifications (
	id INTEGER NOT NULL, 
	user_id INTEGER, 
	title VARCHAR(200) NOT NULL, 
	body TEXT, 
	is_read BOOLEAN NOT NULL, 
	related_entity VARCHAR(50), 
	related_id VARCHAR(50), 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(user_id) REFERENCES users (id) ON DELETE CASCADE
);

CREATE TABLE permissions (
	id INTEGER NOT NULL, 
	code VARCHAR(100) NOT NULL, 
	name VARCHAR(150) NOT NULL, 
	module VARCHAR(50), 
	PRIMARY KEY (id), 
	UNIQUE (code)
);

CREATE TABLE rag_retrieval_traces (
	id INTEGER NOT NULL, 
	trace_id VARCHAR(64) NOT NULL, 
	user_id INTEGER, 
	device_id INTEGER, 
	query_text TEXT NOT NULL, 
	filter_conditions JSON, 
	vector_candidates JSON NOT NULL, 
	lexical_candidates JSON NOT NULL, 
	rrf_candidates JSON NOT NULL, 
	reranked_results JSON NOT NULL, 
	latency_ms INTEGER NOT NULL, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id)
);
CREATE INDEX idx_ragtrace_device ON rag_retrieval_traces (device_id);
CREATE UNIQUE INDEX ix_rag_retrieval_traces_trace_id ON rag_retrieval_traces (trace_id);
CREATE INDEX idx_ragtrace_created ON rag_retrieval_traces (created_at);

CREATE TABLE refresh_tokens (
	id INTEGER NOT NULL, 
	user_id INTEGER NOT NULL, 
	token_hash VARCHAR(64) NOT NULL, 
	family_id VARCHAR(32) NOT NULL, 
	expires_at DATETIME NOT NULL, 
	revoked_at DATETIME, 
	created_at DATETIME NOT NULL, 
	ip_address VARCHAR(64), 
	user_agent VARCHAR(255), 
	PRIMARY KEY (id), 
	FOREIGN KEY(user_id) REFERENCES users (id) ON DELETE CASCADE, 
	UNIQUE (token_hash)
);
CREATE INDEX idx_refresh_tokens_user ON refresh_tokens (user_id);
CREATE INDEX idx_refresh_tokens_family ON refresh_tokens (family_id);

CREATE TABLE role_permissions (
	role_id INTEGER NOT NULL, 
	permission_id INTEGER NOT NULL, 
	PRIMARY KEY (role_id, permission_id), 
	FOREIGN KEY(role_id) REFERENCES roles (id) ON DELETE CASCADE, 
	FOREIGN KEY(permission_id) REFERENCES permissions (id) ON DELETE CASCADE
);

CREATE TABLE roles (
	id INTEGER NOT NULL, 
	code VARCHAR(50) NOT NULL, 
	name VARCHAR(100) NOT NULL, 
	description TEXT, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	UNIQUE (code)
);

CREATE TABLE spare_parts (
	id INTEGER NOT NULL, 
	part_code VARCHAR(50) NOT NULL, 
	name VARCHAR(150) NOT NULL, 
	device_model_id INTEGER, 
	stock_qty INTEGER NOT NULL, 
	unit_price NUMERIC(12, 2), 
	supplier VARCHAR(150), 
	updated_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	UNIQUE (part_code), 
	FOREIGN KEY(device_model_id) REFERENCES device_models (id)
);

CREATE TABLE system_settings (
	id INTEGER NOT NULL, 
	"key" VARCHAR(100) NOT NULL, 
	value TEXT, 
	description TEXT, 
	updated_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	UNIQUE ("key")
);

CREATE TABLE tag_mappings (
	id INTEGER NOT NULL, 
	tag_id INTEGER NOT NULL, 
	connection_id INTEGER, 
	address VARCHAR(255) NOT NULL, 
	register_type VARCHAR(50), 
	scale NUMERIC(18, 8) NOT NULL, 
	"offset" NUMERIC(18, 8) NOT NULL, 
	byte_order VARCHAR(20), 
	poll_interval_ms INTEGER NOT NULL, 
	enabled BOOLEAN NOT NULL, 
	last_value NUMERIC(18, 8), 
	last_timestamp DATETIME, 
	PRIMARY KEY (id), 
	FOREIGN KEY(tag_id) REFERENCES device_tags (id) ON DELETE CASCADE, 
	FOREIGN KEY(connection_id) REFERENCES communication_connections (id) ON DELETE SET NULL
);
CREATE INDEX idx_tag_mapping_address ON tag_mappings (connection_id, address);

CREATE TABLE template_dependencies (
	id INTEGER NOT NULL, 
	template_id INTEGER NOT NULL, 
	dep_type VARCHAR(30) NOT NULL, 
	dep_key VARCHAR(150) NOT NULL, 
	dep_version VARCHAR(30), 
	PRIMARY KEY (id), 
	FOREIGN KEY(template_id) REFERENCES template_registry (id) ON DELETE CASCADE
);
CREATE UNIQUE INDEX uq_template_deps ON template_dependencies (template_id, dep_type, dep_key);

CREATE TABLE template_import_logs (
	id INTEGER NOT NULL, 
	filename VARCHAR(255) NOT NULL, 
	template_name VARCHAR(150), 
	template_id INTEGER, 
	status VARCHAR(20) NOT NULL, 
	reason TEXT, 
	file_size INTEGER, 
	file_sha256 VARCHAR(64), 
	created_by INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(template_id) REFERENCES template_registry (id) ON DELETE SET NULL, 
	FOREIGN KEY(created_by) REFERENCES users (id)
);

CREATE TABLE template_registry (
	id INTEGER NOT NULL, 
	template_uid VARCHAR(64) NOT NULL, 
	name VARCHAR(150) NOT NULL, 
	category VARCHAR(50) NOT NULL, 
	source VARCHAR(20) NOT NULL, 
	description TEXT, 
	author VARCHAR(100), 
	tags JSON, 
	is_public BOOLEAN NOT NULL, 
	is_default BOOLEAN NOT NULL, 
	is_favorite BOOLEAN NOT NULL, 
	scripts_enabled BOOLEAN NOT NULL, 
	current_version INTEGER NOT NULL, 
	created_by INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	updated_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	last_used_at DATETIME, 
	PRIMARY KEY (id), 
	UNIQUE (template_uid), 
	FOREIGN KEY(created_by) REFERENCES users (id)
);
CREATE INDEX ix_template_registry_category ON template_registry (category);
CREATE UNIQUE INDEX uq_template_registry_name_source ON template_registry (name, source);
CREATE INDEX ix_template_registry_source ON template_registry (source);

CREATE TABLE template_usage_logs (
	id INTEGER NOT NULL, 
	template_id INTEGER NOT NULL, 
	version INTEGER, 
	action VARCHAR(30) NOT NULL, 
	target_summary TEXT, 
	created_by INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	FOREIGN KEY(template_id) REFERENCES template_registry (id) ON DELETE CASCADE, 
	FOREIGN KEY(created_by) REFERENCES users (id)
);

CREATE TABLE template_versions (
	id INTEGER NOT NULL, 
	template_id INTEGER NOT NULL, 
	version INTEGER NOT NULL, 
	content JSON NOT NULL, 
	manifest JSON, 
	changelog VARCHAR(300), 
	created_by INTEGER, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	CONSTRAINT uq_template_versions_tid_ver UNIQUE (template_id, version), 
	FOREIGN KEY(template_id) REFERENCES template_registry (id) ON DELETE CASCADE, 
	FOREIGN KEY(created_by) REFERENCES users (id)
);

CREATE TABLE user_roles (
	user_id INTEGER NOT NULL, 
	role_id INTEGER NOT NULL, 
	PRIMARY KEY (user_id, role_id), 
	FOREIGN KEY(user_id) REFERENCES users (id) ON DELETE CASCADE, 
	FOREIGN KEY(role_id) REFERENCES roles (id) ON DELETE CASCADE
);

CREATE TABLE users (
	id INTEGER NOT NULL, 
	username VARCHAR(50) NOT NULL, 
	hashed_password VARCHAR(255) NOT NULL, 
	full_name VARCHAR(100), 
	email VARCHAR(150), 
	is_active BOOLEAN NOT NULL, 
	is_superuser BOOLEAN NOT NULL, 
	must_change_password BOOLEAN DEFAULT (0) NOT NULL, 
	last_login_at DATETIME, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	updated_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	PRIMARY KEY (id), 
	UNIQUE (username)
);

CREATE TABLE work_orders (
	id INTEGER NOT NULL, 
	device_id INTEGER, 
	alarm_id INTEGER, 
	title VARCHAR(200) NOT NULL, 
	order_type VARCHAR(30), 
	priority VARCHAR(20), 
	status VARCHAR(20) NOT NULL, 
	assigned_to INTEGER, 
	created_by INTEGER, 
	due_date DATE, 
	closed_at DATETIME, 
	created_at DATETIME DEFAULT (CURRENT_TIMESTAMP), 
	description TEXT, 
	diagnosis_id INTEGER, 
	sop_id INTEGER, 
	PRIMARY KEY (id), 
	FOREIGN KEY(device_id) REFERENCES devices (id) ON DELETE SET NULL, 
	FOREIGN KEY(alarm_id) REFERENCES alarms (id) ON DELETE SET NULL, 
	FOREIGN KEY(assigned_to) REFERENCES users (id), 
	FOREIGN KEY(created_by) REFERENCES users (id), 
	FOREIGN KEY(diagnosis_id) REFERENCES ai_diagnoses (id) ON DELETE SET NULL, 
	FOREIGN KEY(sop_id) REFERENCES maintenance_sop (id) ON DELETE SET NULL
);
CREATE TABLE IF NOT EXISTS alembic_version (version_num VARCHAR(32) NOT NULL, CONSTRAINT alembic_version_pkc PRIMARY KEY (version_num));
