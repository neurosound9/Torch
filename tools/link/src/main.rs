//! The way over the internet, for people without a server, a VPN or an open port in their router.
//!
//! Torch starts this beside itself and speaks to it over 127.0.0.1, as if the other computer were this one:
//!
//!   TorchLink host --port <Torch's port> --key <file>     makes this computer reachable under an id
//!   TorchLink join --id <id>                              opens a local port that leads to the host
//!
//! Live sound goes in datagrams to the same local port and comes out at Torch's port over there. On the way each one is
//! marked with the local port of its sender, [u16 port][datagram], and nothing is sent again.
//!
//! The link itself is iroh (QUIC, TLS 1.3): the two find each other by the id, then talk directly. Where
//! routers do not allow that, a public relay passes the encrypted packets on. What happens is told on stdout,
//! one line each: `id`, `port`, `net up|down`, `link direct|relay <ms>`, `link connecting`, `link failed <why>`,
//! `guests <direct> <relayed>`. An empty line now and then shows that Torch is still there; when nobody
//! reads any more, this program ends.

use std::{collections::HashMap, io::Write, net::Ipv4Addr, sync::{Arc, Mutex}, time::{Duration, Instant}};

use iroh::{endpoint::{presets, Connection, QuicTransportConfig, RecvStream, SendStream}, Endpoint, EndpointAddr, EndpointId, SecretKey};
use tokio::{io::AsyncWriteExt, net::{TcpListener, TcpStream, UdpSocket}, time::{interval, sleep, timeout}};

const ALPN: &[u8] = b"torch/1";
/// The side that opens a stream has to write first, or the other one does not hear of it.
const HELLO: &[u8; 5] = b"torch";

type Failure = Box<dyn std::error::Error + Send + Sync>;

fn tell(line: &str) {
    let mut out = std::io::stdout().lock();
    if writeln!(out, "{line}").and_then(|_| out.flush()).is_err() {
        std::process::exit(0);
    }
}

struct Args(Vec<String>);

impl Args {
    fn has(&self, name: &str) -> bool {
        self.0.iter().any(|a| a == name)
    }
    fn get(&self, name: &str) -> Option<&str> {
        self.0.iter().position(|a| a == name).and_then(|i| self.0.get(i + 1)).map(String::as_str)
    }
}

/// Stays the same from one start to the next, so that an invite keeps working.
fn key_from(path: &str) -> Result<SecretKey, Failure> {
    if let Ok(bytes) = std::fs::read(path) {
        if let Ok(bytes) = <[u8; 32]>::try_from(bytes.as_slice()) {
            return Ok(SecretKey::from_bytes(&bytes));
        }
    }
    let key = SecretKey::generate();
    let mut options = std::fs::OpenOptions::new();
    options.write(true).create(true).truncate(true);
    #[cfg(unix)]
    std::os::unix::fs::OpenOptionsExt::mode(&mut options, 0o600);
    options.open(path)?.write_all(&key.to_bytes())?;
    Ok(key)
}

async fn endpoint(args: &Args, key: Option<SecretKey>) -> Result<Endpoint, Failure> {
    // --local: no meeting point, no relay; only for tests
    let mut b = if args.has("--local") { Endpoint::builder(presets::Minimal) } else { Endpoint::builder(presets::N0) };
    if args.has("--relay-only") {
        b = b.clear_ip_transports();
    }
    if let Some(key) = key {
        b = b.secret_key(key);
    }
    // when the other computer goes away without a word, find out soon
    let transport = QuicTransportConfig::builder()
        .max_idle_timeout(Some(Duration::from_secs(12).try_into()?))
        .keep_alive_interval(Duration::from_secs(3))
        .build();
    Ok(b.transport_config(transport).alpns(vec![ALPN.to_vec()]).bind().await?)
}

/// Both directions, until both are done. What one side closes, the other one sees closed.
async fn carry(tcp: TcpStream, mut send: SendStream, mut recv: RecvStream) {
    let _ = tcp.set_nodelay(true);
    let (mut from, mut to) = tcp.into_split();
    let out = async {
        let r = tokio::io::copy(&mut from, &mut send).await;
        let _ = send.finish();
        r.is_ok()
    };
    let back = async {
        let r = tokio::io::copy(&mut recv, &mut to).await;
        let _ = to.shutdown().await;
        r.is_ok()
    };
    tokio::pin!(out, back);
    // a half that stays open for long after the other has ended leads nowhere
    tokio::select! {
        _ = &mut out => { let _ = timeout(Duration::from_secs(5), &mut back).await; }
        _ = &mut back => { let _ = timeout(Duration::from_secs(5), &mut out).await; }
    }
}

const MOST_SOCKETS: usize = 64;
const FORGET: Duration = Duration::from_secs(30);

fn marked(port: u16, data: &[u8]) -> bytes::Bytes {
    let mut all = Vec::with_capacity(data.len() + 2);
    all.extend_from_slice(&port.to_le_bytes());
    all.extend_from_slice(data);
    all.into()
}

/// At the host: every guest's socket gets one here too, so that Torch can tell them apart and answer.
async fn deliver(c: Connection, port: u16) {
    let mut known: HashMap<u16, (Arc<UdpSocket>, Instant, tokio::task::JoinHandle<()>)> = HashMap::new();
    while let Ok(data) = c.read_datagram().await {
        if data.len() < 2 {
            continue;
        }
        let from = u16::from_le_bytes([data[0], data[1]]);
        if !known.contains_key(&from) {
            known.retain(|_, k| k.1.elapsed() < FORGET || { k.2.abort(); false });
            if known.len() >= MOST_SOCKETS {
                continue;
            }
            let Ok(socket) = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0)).await else { continue };
            if socket.connect((Ipv4Addr::LOCALHOST, port)).await.is_err() {
                continue;
            }
            let socket = Arc::new(socket);
            let (back, way) = (socket.clone(), c.clone());
            let task = tokio::spawn(async move {
                let mut buffer = [0u8; 2048];
                while way.close_reason().is_none() {
                    match back.recv(&mut buffer).await {
                        Ok(n) => { let _ = way.send_datagram(marked(from, &buffer[..n])); }
                        Err(_) => sleep(Duration::from_millis(5)).await,
                    }
                }
            });
            known.insert(from, (socket, Instant::now(), task));
        }
        if let Some(k) = known.get_mut(&from) {
            k.1 = Instant::now();
            let _ = k.0.send(&data[2..]).await;
        }
    }
    for k in known.values() {
        k.2.abort();
    }
}

/// (over a relay, round trip in ms) of the way the packets take now.
fn way(c: &Connection) -> Option<(bool, u128)> {
    let paths = c.paths();
    let way = paths.iter().find(|p| p.is_selected()).map(|p| (p.is_relay(), p.rtt().as_millis()));
    way
}

/// Tells whether the meeting point can be reached at all, for as long as the program runs.
fn watch_net(ep: Endpoint, local: bool) {
    tokio::spawn(async move {
        loop {
            let up = local || timeout(Duration::from_secs(12), ep.online()).await.is_ok();
            tell(if up { "net up" } else { "net down" });
            sleep(Duration::from_secs(if up { 10 } else { 2 })).await;
        }
    });
}

async fn host(args: Args) -> Result<(), Failure> {
    let port: u16 = args.get("--port").ok_or("--port is missing")?.parse()?;
    let ep = endpoint(&args, Some(key_from(args.get("--key").ok_or("--key is missing")?)?)).await?;
    tell(&format!("id {}", ep.id()));
    for a in ep.bound_sockets() {
        tell(&format!("socket {a}"));
    }
    watch_net(ep.clone(), args.has("--local"));

    let guests: Arc<Mutex<Vec<Connection>>> = Default::default();
    let known = guests.clone();
    tokio::spawn(async move {
        let mut every = interval(Duration::from_secs(1));
        loop {
            every.tick().await;
            let mut known = known.lock().unwrap();
            known.retain(|c| c.close_reason().is_none());
            let relayed = known.iter().filter(|c| way(c).is_some_and(|w| w.0)).count();
            tell(&format!("guests {} {relayed}", known.len() - relayed));
        }
    });

    while let Some(incoming) = ep.accept().await {
        let guests = guests.clone();
        tokio::spawn(async move {
            let Ok(Ok(c)) = timeout(Duration::from_secs(15), async { incoming.accept()?.await.map_err(Failure::from) }).await else { return };
            {
                let mut g = guests.lock().unwrap();
                g.retain(|c| c.close_reason().is_none());
                if g.len() >= 32 {
                    return;
                }
                g.push(c.clone());
            }
            tokio::spawn(deliver(c.clone(), port));
            while let Ok((send, mut recv)) = c.accept_bi().await {
                tokio::spawn(async move {
                    let mut hello = [0u8; HELLO.len()];
                    if !matches!(timeout(Duration::from_secs(10), recv.read_exact(&mut hello)).await, Ok(Ok(_))) || &hello != HELLO {
                        return;
                    }
                    if let Ok(tcp) = TcpStream::connect((Ipv4Addr::LOCALHOST, port)).await {
                        carry(tcp, send, recv).await;
                    }
                });
            }
        });
    }
    Ok(())
}

async fn join(args: Args) -> Result<(), Failure> {
    let id: EndpointId = args.get("--id").ok_or("--id is missing")?.parse()?;
    let mut host = EndpointAddr::from(id);
    if let Some(a) = args.get("--at") {
        host = host.with_ip_addr(a.parse()?);
    }
    // the same number for both kinds
    let mut tries = 0;
    let (listener, air) = loop {
        let listener = TcpListener::bind((Ipv4Addr::LOCALHOST, 0)).await?;
        match UdpSocket::bind(listener.local_addr()?).await {
            Ok(air) => break (listener, Arc::new(air)),
            Err(e) if tries > 20 => return Err(e.into()),
            Err(_) => tries += 1,
        }
    };
    let ep = endpoint(&args, None).await?;
    tell(&format!("port {}", listener.local_addr()?.port()));
    watch_net(ep.clone(), args.has("--local"));

    let (now, mut link) = tokio::sync::watch::channel::<Option<Connection>>(None);
    tokio::spawn(async move {
        let mut pause = 1;
        loop {
            tell("link connecting");
            match timeout(Duration::from_secs(20), ep.connect(host.clone(), ALPN)).await {
                Ok(Ok(c)) => {
                    pause = 1;
                    let _ = now.send(Some(c.clone()));
                    let began = Instant::now();
                    while c.close_reason().is_none() {
                        if let Some((relayed, ms)) = way(&c) {
                            tell(&format!("link {} {ms}", if relayed { "relay" } else { "direct" }));
                        }
                        // the first seconds decide whether it becomes a direct one
                        let next = Duration::from_millis(if began.elapsed().as_secs() < 5 { 200 } else { 1000 });
                        let _ = timeout(next, c.closed()).await;
                    }
                    let _ = now.send(None);
                }
                Ok(Err(e)) => tell(&format!("link failed {}", e.to_string().replace(['\r', '\n'], " "))),
                Err(_) => tell("link failed timeout"),
            }
            sleep(Duration::from_secs(pause)).await;
            pause = (pause * 2).min(8);
        }
    });

    let (mine, way) = (air.clone(), link.clone());
    let senders: Arc<Mutex<HashMap<u16, Instant>>> = Default::default();
    let heard = senders.clone();
    tokio::spawn(async move {
        let mut buffer = [0u8; 2048];
        loop {
            match mine.recv_from(&mut buffer).await {
                Ok((n, from)) => {
                    {
                        let mut s = heard.lock().unwrap();
                        s.retain(|_, t| t.elapsed() < FORGET);
                        if s.len() < MOST_SOCKETS || s.contains_key(&from.port()) {
                            s.insert(from.port(), Instant::now());
                        }
                    }
                    let c = way.borrow().clone();
                    if let Some(c) = c {
                        let _ = c.send_datagram(marked(from.port(), &buffer[..n]));
                    }
                }
                Err(_) => sleep(Duration::from_millis(5)).await,
            }
        }
    });
    let mut back = link.clone();
    tokio::spawn(async move {
        loop {
            let c = back.borrow_and_update().clone();
            if let Some(c) = c {
                while let Ok(data) = c.read_datagram().await {
                    if data.len() < 2 {
                        continue;
                    }
                    let to = u16::from_le_bytes([data[0], data[1]]);
                    // only to those here who have asked
                    let known = senders.lock().unwrap().contains_key(&to);
                    if known {
                        let _ = air.send_to(&data[2..], (Ipv4Addr::LOCALHOST, to)).await;
                    }
                }
            }
            if back.changed().await.is_err() {
                return;
            }
        }
    });

    loop {
        let (tcp, _) = listener.accept().await?;
        // without a way to the host, Torch should see a closed door and not an open one with nobody behind it
        let Some(c) = link.borrow_and_update().clone() else { continue };
        tokio::spawn(async move {
            if let Ok((mut send, recv)) = c.open_bi().await {
                if send.write_all(HELLO).await.is_ok() {
                    carry(tcp, send, recv).await;
                }
            }
        });
    }
}

#[tokio::main]
async fn main() {
    let mut all: Vec<String> = std::env::args().skip(1).collect();
    let what = if all.is_empty() { String::new() } else { all.remove(0) };
    tokio::spawn(async {
        loop {
            sleep(Duration::from_secs(2)).await;
            tell("");
        }
    });
    let r = match what.as_str() {
        "host" => host(Args(all)).await,
        "join" => join(Args(all)).await,
        _ => Err("TORCHLink belongs to TORCH, which starts it by itself".into()),
    };
    if let Err(e) = r {
        tell(&format!("error {}", e.to_string().replace(['\r', '\n'], " ")));
        std::process::exit(1);
    }
}
