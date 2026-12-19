-- DesignCore 云盘元数据表（MySQL 5.7.3 兼容）
-- 约定：utf8mb4 + InnoDB；时延字段统一用 BIGINT 毫秒时间戳；
-- BINARY(16) 存 16 字节随机 ID，BINARY(32) 存 SHA-256 摘要；
-- 所有索引的键长都小于 767 字节（早期 InnoDB 行格式上限）。

CREATE TABLE IF NOT EXISTS users (
  id INT UNSIGNED NOT NULL AUTO_INCREMENT,
  username VARCHAR(32) NOT NULL,
  password_salt BINARY(16) NOT NULL,
  password_iterations INT NOT NULL,
  password_key BINARY(32) NOT NULL,
  quota_bytes BIGINT UNSIGNED NOT NULL DEFAULT 0,
  used_bytes BIGINT UNSIGNED NOT NULL DEFAULT 0,
  created_at BIGINT NOT NULL,
  PRIMARY KEY (id),
  UNIQUE KEY uq_users_username (username)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS sessions (
  token_hash BINARY(32) NOT NULL,
  user_id INT UNSIGNED NOT NULL,
  expires_at BIGINT NOT NULL,
  revoked TINYINT NOT NULL DEFAULT 0,
  created_at BIGINT NOT NULL,
  PRIMARY KEY (token_hash),
  KEY ix_sessions_user_expiry (user_id, expires_at),
  KEY ix_sessions_expiry (expires_at),
  CONSTRAINT fk_sessions_user FOREIGN KEY (user_id) REFERENCES users (id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS blobs (
  id BINARY(16) NOT NULL,
  sha256 BINARY(32) NOT NULL,
  size_bytes BIGINT UNSIGNED NOT NULL,
  storage_key VARCHAR(255) NOT NULL,
  status TINYINT NOT NULL DEFAULT 1,
  created_at BIGINT NOT NULL,
  PRIMARY KEY (id),
  UNIQUE KEY uq_blobs_hash_size (sha256, size_bytes),
  KEY ix_blobs_status (status)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS file_entries (
  id BINARY(16) NOT NULL,
  owner_id INT UNSIGNED NOT NULL,
  parent_id BINARY(16) NOT NULL,
  name VARCHAR(255) NOT NULL,
  name_key VARBINARY(255) NOT NULL,
  blob_id BINARY(16) NOT NULL,
  size_bytes BIGINT UNSIGNED NOT NULL,
  version INT NOT NULL DEFAULT 1,
  created_at BIGINT NOT NULL,
  updated_at BIGINT NOT NULL,
  PRIMARY KEY (id),
  UNIQUE KEY uq_file_owner_parent_name (owner_id, parent_id, name_key),
  KEY ix_file_blob (blob_id),
  KEY ix_file_owner_blob (owner_id, blob_id),
  CONSTRAINT fk_file_owner FOREIGN KEY (owner_id) REFERENCES users (id),
  CONSTRAINT fk_file_blob FOREIGN KEY (blob_id) REFERENCES blobs (id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS upload_sessions (
  transfer_id BINARY(16) NOT NULL,
  owner_id INT UNSIGNED NOT NULL,
  parent_id BINARY(16) NOT NULL,
  target_name VARCHAR(255) NOT NULL,
  name_key VARBINARY(255) NOT NULL,
  sha256 BINARY(32) NOT NULL,
  total_size BIGINT UNSIGNED NOT NULL,
  chunk_size INT UNSIGNED NOT NULL,
  state TINYINT NOT NULL DEFAULT 1,
  accepted_offset BIGINT UNSIGNED NOT NULL DEFAULT 0,
  durable_offset BIGINT UNSIGNED NOT NULL DEFAULT 0,
  version INT NOT NULL DEFAULT 0,
  conflict_policy TINYINT NOT NULL DEFAULT 0,
  temporary_key VARCHAR(255) NOT NULL,
  expires_at BIGINT NOT NULL,
  result_blob_id BINARY(16) NULL,
  result_file_id BINARY(16) NULL,
  result_name VARCHAR(255) NULL,
  created_at BIGINT NOT NULL,
  updated_at BIGINT NOT NULL,
  PRIMARY KEY (transfer_id),
  KEY ix_upload_owner_state_expiry (owner_id, state, expires_at),
  KEY ix_upload_expiry (expires_at),
  CONSTRAINT fk_upload_owner FOREIGN KEY (owner_id) REFERENCES users (id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;