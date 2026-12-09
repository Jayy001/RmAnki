// Local throwaway sync server for tests: SYNC_USER1=user:pass SYNC_PORT=.. SYNC_HOST=127.0.0.1 SYNC_BASE=dir
fn main() {
    println!("{}", anki::sync::http_server::SimpleServer::run());
}
