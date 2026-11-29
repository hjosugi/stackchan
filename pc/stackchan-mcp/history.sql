-- Supabase SQL Editor で実行する。ユーザーの登録・メール確認は Supabase Auth を使う。
begin;
create table if not exists public.stackchan_readings (
  id uuid primary key default gen_random_uuid(),
  owner_id uuid not null default auth.uid() references auth.users(id) on delete cascade,
  created_at timestamptz not null default now(),
  battery_percent smallint check (battery_percent between 0 and 100),
  head_touches bigint not null check (head_touches >= 0),
  uptime_s bigint not null check (uptime_s >= 0)
);
create index if not exists stackchan_readings_owner_time on public.stackchan_readings (owner_id, created_at desc);
alter table public.stackchan_readings enable row level security;
revoke all on public.stackchan_readings from public, anon, authenticated;
grant select, insert (battery_percent, head_touches, uptime_s) on public.stackchan_readings to authenticated;
drop policy if exists stackchan_read_own on public.stackchan_readings;
create policy stackchan_read_own on public.stackchan_readings for select to authenticated
  using (owner_id = (select auth.uid()));
drop policy if exists stackchan_write_own on public.stackchan_readings;
create policy stackchan_write_own on public.stackchan_readings for insert to authenticated
  with check (owner_id = (select auth.uid()));
commit;
