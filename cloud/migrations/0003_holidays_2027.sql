-- Uttar Pradesh 2027 holiday calendar for the family clock.
-- Sources: UP General Administration Department notification dated 17 Nov 2026
-- (26 NI Act public holidays + Maharishi Valmiki Jayanti, 27 restricted holidays,
-- annual bank closing 1 Apr 2027, executive-order holidays). Restricted/optional
-- holidays are not included; bank-only 2nd/4th Saturdays that coincide with a public
-- holiday are folded into that public holiday.

CREATE TABLE IF NOT EXISTS holidays (
  id TEXT PRIMARY KEY,
  year INTEGER NOT NULL,
  month INTEGER NOT NULL,
  day INTEGER NOT NULL,
  title TEXT NOT NULL,
  category TEXT NOT NULL, -- public | executive | bank
  created_at INTEGER NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_holidays_date ON holidays (year, month, day);

INSERT OR IGNORE INTO holidays (id, year, month, day, title, category, created_at) VALUES
  ('h2027_01', 2027, 1, 9, '2nd Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_02', 2027, 1, 14, 'Makar Sankranti', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_03', 2027, 1, 15, 'Guru Gobind Singh Jayanti', 'executive', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_04', 2027, 1, 23, '4th Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_05', 2027, 1, 26, 'Republic Day', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_06', 2027, 2, 13, '2nd Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_07', 2027, 2, 20, 'Sant Ravidas Jayanti', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_08', 2027, 2, 27, '4th Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_09', 2027, 3, 6, 'Mahashivratri', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_10', 2027, 3, 10, 'Eid-ul-Fitr', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_11', 2027, 3, 13, '2nd Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_12', 2027, 3, 22, 'Holika Dahan', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_13', 2027, 3, 23, 'Holi', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_14', 2027, 3, 26, 'Good Friday', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_15', 2027, 3, 27, '4th Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_16', 2027, 4, 1, 'Annual Bank Closing', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_17', 2027, 4, 10, '2nd Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_18', 2027, 4, 14, 'Dr B.R. Ambedkar Jayanti', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_19', 2027, 4, 15, 'Ram Navami', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_20', 2027, 4, 19, 'Mahavir Jayanti', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_21', 2027, 4, 24, '4th Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_22', 2027, 5, 8, '2nd Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_23', 2027, 5, 17, 'Eid-uz-Zuha (Bakrid)', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_24', 2027, 5, 20, 'Buddha Purnima', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_25', 2027, 5, 22, '4th Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_26', 2027, 6, 12, '2nd Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_27', 2027, 6, 16, 'Muharram', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_28', 2027, 6, 26, '4th Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_29', 2027, 7, 10, '2nd Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_30', 2027, 7, 24, '4th Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_31', 2027, 8, 14, '2nd Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_32', 2027, 8, 15, 'Independence Day / Eid-e-Milad', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_33', 2027, 8, 17, 'Raksha Bandhan', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_34', 2027, 8, 24, 'Janmashtami', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_35', 2027, 8, 28, '4th Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_36', 2027, 9, 11, '2nd Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_37', 2027, 9, 25, '4th Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_38', 2027, 10, 2, 'Mahatma Gandhi Jayanti', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_39', 2027, 10, 8, 'Dussehra Mahanavami', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_40', 2027, 10, 9, 'Vijayadashami', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_41', 2027, 10, 15, 'Maharishi Valmiki Jayanti', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_42', 2027, 10, 23, '4th Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_43', 2027, 10, 29, 'Diwali', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_44', 2027, 10, 30, 'Govardhan Puja', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_45', 2027, 10, 31, 'Bhai Dooj / Chitragupta Jayanti', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_46', 2027, 11, 13, '2nd Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_47', 2027, 11, 14, 'Guru Nanak Jayanti / Kartik Purnima', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_48', 2027, 11, 24, 'Guru Tegh Bahadur Shahidi Diwas', 'executive', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_49', 2027, 11, 27, '4th Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_50', 2027, 12, 11, '2nd Saturday Bank Closed', 'bank', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_51', 2027, 12, 12, 'Hazrat Ali Jayanti', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('h2027_52', 2027, 12, 25, 'Christmas Day', 'public', CAST(strftime('%s', 'now') AS INTEGER) * 1000);
