//! What a server says about one title, library or person can make no sense. Only that is missing
//! then: never the list it is in, its page or the app.
use serde_json::{Value, json};

use crate::{
    catalog::{Catalog, PlaylistType},
    live::tests::{TestResult, plex},
    metadata::Metadata,
    net::{Client, Error, Result, Session},
};
use mpx_core_rs::LibraryQuery;
use mpx_protocol::{MediaItem, MediaKind};

/// What no list should hold.
fn nonsense() -> [Value; 5] {
    [
        json!({"odd": true}),
        json!(7),
        json!(null),
        json!("text"),
        json!([[]]),
    ]
}

/// `rows` with nonsense among them.
fn among(rows: &[Value]) -> Value {
    let (first, rest) = rows.split_at(1);
    [first, &nonsense(), rest].concat().into()
}

/// A server that answers these paths, and is otherwise empty.
fn server(answers: impl Into<Vec<(&'static str, Value)>>) -> TestResult<Session> {
    let answers = answers.into();
    let origin = plex(move |_, asked| {
        let answer = answers.iter().find(|(path, _)| *path == asked);
        answer.map(|(_, body)| (200, body.clone()))
    })?;
    Ok(Client::new(Some(&origin))?.connect_with_token("account")?)
}

fn title(key: &str) -> Value {
    json!({"ratingKey": key, "type": "movie", "title": format!("Title {key}"),
        "Media": [{"Part": [{"key": "/part"}]}]})
}

/// Three titles, the second with odd details.
fn titles() -> Vec<Value> {
    let mut odd = title("2");
    for (name, value) in [
        ("year", json!({"odd": true})),
        ("thumb", json!(null)),
        ("summary", json!([1])),
        ("rating", json!("great")),
        ("Genre", json!("Drama")),
        ("Role", json!([{"role": "Nobody"}, 4])),
    ] {
        odd[name] = value;
    }
    vec![title("1"), odd, title("3")]
}

fn keys(items: Vec<Metadata>) -> Vec<String> {
    items.into_iter().map(|item| item.rating_key).collect()
}

struct List {
    name: &'static str,
    path: &'static str,
    rows: Vec<Value>,
    around: fn(Value) -> Value,
    read: fn(&Session) -> Result<Vec<String>>,
}

fn metadata(rows: Value) -> Value {
    json!({"MediaContainer": {"Metadata": rows}})
}
fn directory(rows: Value) -> Value {
    json!({"MediaContainer": {"Directory": rows}})
}
fn hub(rows: Value) -> Value {
    json!({"MediaContainer": {"Hub": rows}})
}
fn named(id: &str) -> Value {
    json!({"key": id, "title": format!("Name {id}"), "type": "movie"})
}
fn with(mut rows: Vec<Value>, name: &str, odd: Value) -> Vec<Value> {
    rows[1][name] = odd;
    rows
}

fn lists() -> Vec<List> {
    let odd = || json!({"odd": [1]});
    let ids = ["1", "2", "3"];
    let of_titles = |name, path, read| List {
        name,
        path,
        rows: titles(),
        around: metadata,
        read,
    };
    let keyed = |name, path, read| List {
        name,
        path,
        rows: with(ids.map(named).into(), "thumb", odd()),
        around: directory,
        read,
    };
    let hubs = |name, path, read| List {
        name,
        path,
        rows: ids
            .map(|id| {
                json!({"title": format!("Hub {id}"), "key": 7, "more": "?", "size": odd_size(id),
                    "Metadata": among(&[title(id)])})
            })
            .into(),
        around: hub,
        read,
    };
    vec![
        of_titles("children", "/library/metadata/9/children", |s| {
            s.children("9").map(keys)
        }),
        of_titles("songs", "/library/metadata/9/allLeaves", |s| {
            s.songs("9").map(keys)
        }),
        of_titles("a collection", "/library/collections/9/children", |s| {
            s.collection_children("9").map(keys)
        }),
        of_titles("a playlist", "/playlists/9/items", |s| {
            s.playlist_items("9").map(keys)
        }),
        of_titles("a library", "/library/sections/1/all", |s| {
            let page = s.library_page("1", &LibraryQuery::new(1, None), 0)?;
            assert_eq!((page.sent, page.total), (8, 8));
            Ok(keys(page.items))
        }),
        of_titles("what somebody is in", "/library/sections/1/all", |s| {
            let found = s.appearances(5, &[("1".into(), MediaKind::Movie)])?;
            Ok(keys(found.movies))
        }),
        of_titles("Continue Watching", "/hubs/continueWatching", |s| {
            let shelf = s.continue_watching()?;
            let items = shelf.map(|shelf| shelf.items).unwrap_or_default();
            Ok(items.iter().map(|item| item.key().to_owned()).collect())
        }),
        of_titles("the watchlist", "/library/sections/watchlist/all", |s| {
            let items = s.watchlist()?;
            Ok(items.into_iter().map(|item| item.rating_key).collect())
        }),
        of_titles("collections", "/library/sections/1/collections", |s| {
            let all = s.collections("1")?;
            Ok(all.into_iter().map(|c| c.rating_key).collect())
        }),
        List {
            name: "playlists",
            path: "/playlists",
            rows: ids
                .map(|id| {
                    json!({"ratingKey": id, "title": "Mix", "playlistType": "audio",
                        "smart": [], "leafCount": "-1", "composite": 7})
                })
                .into_iter()
                .chain([json!({"ratingKey": "4", "title": "Films", "playlistType": "video"})])
                .chain([json!({"ratingKey": "5", "title": "?", "playlistType": {"odd": 1}})])
                .collect(),
            around: metadata,
            read: |s| {
                let all = s.playlists(PlaylistType::Audio)?;
                Ok(all.into_iter().map(|p| p.rating_key).collect())
            },
        },
        keyed("libraries", "/library/sections", |s| {
            let all = s.libraries()?;
            Ok(all
                .into_iter()
                .map(|l| l.source.directory_id.clone())
                .collect())
        }),
        keyed("values of a filter", "/genres", |s| {
            let all = s.filter_values("/genres")?;
            Ok(all.into_iter().map(|value| value.key).collect())
        }),
        keyed("categories", "/library/sections/1/categories", |s| {
            let all = s.categories("1")?;
            Ok(all.into_iter().map(|category| category.key).collect())
        }),
        hubs("the rows of Home", "/hubs", |s| {
            Ok(s.home_hubs()?
                .into_iter()
                .flat_map(|h| keys(h.items))
                .collect())
        }),
        hubs("the rows of a library", "/hubs/sections/1", |s| {
            let hubs = s.section_hubs("1", 9)?;
            Ok(hubs.into_iter().flat_map(|h| keys(h.items)).collect())
        }),
        hubs("search", "/hubs/search", |s| {
            s.search("x").map(|found| keys(found.items))
        }),
        List {
            name: "people that search finds",
            path: "/hubs/search",
            rows: ids
                .map(|id| {
                    json!({"tag": format!("Name {id}"), "thumb": 7.5, "librarySectionTitle": null,
                        "key": format!("/library/sections/1/all?actor={id}")})
                })
                .into(),
            around: |rows| hub(json!([{"type": "actor", "Directory": rows}])),
            read: |s| {
                let people = s.search("x")?.people.into_iter();
                Ok(people
                    .filter_map(|p| p.number.map(|n| n.to_string()))
                    .collect())
            },
        },
        List {
            name: "rooms",
            path: "/rooms",
            rows: with(
                ids.map(|id| {
                    json!({"id": id, "title": "Film", "users": [{"id": 1}, {"id": 2}],
                        "syncplayPort": 443, "startsAt": 5})
                })
                .into(),
                "syncplayPort",
                odd(),
            ),
            around: |rows| json!({"rooms": rows}),
            read: |s| Ok(s.rooms()?.into_iter().map(|room| room.id).collect()),
        },
        List {
            name: "profiles",
            path: "/api/v2/home/users",
            rows: with(
                ids.map(|id| json!({"id": 1, "uuid": id, "title": "Kim"}))
                    .into(),
                "protected",
                odd(),
            ),
            around: |rows| json!({"id": 1, "users": rows}),
            read: |s| Ok(s.profiles()?.into_iter().map(|p| p.uuid).collect()),
        },
        List {
            name: "friends",
            path: "/community/api",
            rows: ids
                .map(|id| json!({"user": {"idRaw": id, "username": "kim", "avatar": [id]}}))
                .into_iter()
                .chain([json!({"user": "nobody"}), json!({"user": ["nobody"]})])
                .collect(),
            around: |rows| json!({"data": {"allFriendsV2": rows}}),
            read: |s| Ok(s.friends()?.into_iter().map(|f| f.id.to_string()).collect()),
        },
    ]
}

fn odd_size(id: &str) -> Value {
    if id == "2" { json!([]) } else { json!(1) }
}

#[test]
fn one_odd_row_never_hides_the_rest() -> TestResult {
    for list in lists() {
        let session = server([(list.path, (list.around)(among(&list.rows)))])?;
        let read = (list.read)(&session).map_err(|error| format!("{}: {error}", list.name))?;
        assert_eq!(read, ["1", "2", "3"], "{}", list.name);
    }
    Ok(())
}

#[test]
fn what_is_no_such_list_is_an_error_and_not_an_empty_one() -> TestResult {
    for list in lists() {
        // A hub is itself a row, which may hold nothing that can be shown.
        let no_list = match list.name {
            "people that search finds" => hub(json!("none")),
            _ => (list.around)(json!("none")),
        };
        // The profiles of a home may come as a bare list too.
        let other = match list.name {
            "profiles" => json!({}),
            _ => json!([]),
        };
        for body in [other, no_list] {
            let session = server([(list.path, body.clone())])?;
            let read = (list.read)(&session);
            assert!(read.is_err(), "{}: {body}", list.name);
        }
    }
    Ok(())
}

#[test]
fn the_app_opens_with_an_odd_server_library_and_film_among_the_good_ones() -> TestResult {
    let uri = std::sync::Arc::new(std::sync::Mutex::new(String::new()));
    let listed = uri.clone();
    let origin = plex(move |_, path| {
        let uri = listed.lock().ok()?.clone();
        let here = json!({"uri": uri, "protocol": "http", "address": [], "port": "?", "local": true,
            "relay": 0});
        let den = json!({"name": {"odd": 1}, "provides": "server", "clientIdentifier": "den",
            "owned": "yes", "productVersion": 3, "accessToken": null,
            "connections": [{"uri": 7}, null, {"uri": "x", "protocol": "smoke"}, here]});
        let film = json!({"ratingKey": "5", "type": "movie", "title": "Film", "year": [],
            "duration": "?", "Media": [{"width": {}, "Part": [{"key": "/part", "Stream": null}]}]});
        let body = match path {
            "/api/v2/user" => json!({"id": "1", "title": [], "username": "kim", "thumb": 5}),
            "/api/v2/resources" => among(&[den]),
            "/library/sections" => directory(among(&[
                json!({"key": "1", "type": "movie", "title": {"odd": 1}}),
                json!({"key": "one", "type": "movie", "title": "No number"}),
                json!({"key": 2, "type": "show", "title": "Shows"}),
            ])),
            "/library/sections/1/all" => metadata(among(&[film])),
            "/hubs" => {
                hub(json!([{"title": "New", "Metadata": among(&[title("6")])}, {"title": 1}, 3]))
            }
            "/hubs/continueWatching" => hub(json!([null, {"Metadata": among(&[title("7")])}])),
            "/livetv/dvrs" => json!({"MediaContainer": {"Dvr": among(&[
                json!({"key": 9, "lineup": "x", "epgIdentifier": "epg"})])}}),
            "/livetv/epg/channels" => json!({"MediaContainer": {"Channel": among(&[
                json!({"key": "c1", "title": "One", "vcn": 4, "thumb": {}})])}}),
            _ => return None,
        };
        Some((200, body))
    })?;
    uri.lock().map_err(|_| "uri")?.clone_from(&origin);
    let session = Client::new(Some(&origin))?.connect_with_token("account")?;
    assert_eq!(session.user.name(), "kim");
    assert_eq!(session.endpoint.server_name, "den");

    let check = |catalog: Catalog| {
        let errors = [catalog.live_error, catalog.recent_error, catalog.hubs_error];
        assert_eq!(errors, [None, None, None]);
        let mut sections: Vec<_> = catalog.sections.into_keys().collect();
        sections.sort();
        assert_eq!(sections, ["1", "2"]);
        // A library without a name is called by its kind.
        assert_eq!(catalog.shelves[0].title, "Movies");
        let key = |item: &MediaItem| item.key().to_owned();
        let channels: Vec<_> = catalog.shelves[2].items.iter().map(key).collect();
        // The first page does not wait for them.
        assert!(catalog.is_live_due || channels == ["c1"]);
        let recent = catalog.shelves.last().map(|shelf| key(&shelf.items[0]));
        assert_eq!(recent.as_deref(), Some("7"));
        assert_eq!(catalog.hubs.len(), 1);
        assert_eq!(catalog.hubs[0].items[0].rating_key, "6");
        catalog.shelves[0].items.iter().map(key).collect::<Vec<_>>()
    };
    assert!(check(session.launch_catalog()?).is_empty());
    assert_eq!(check(session.catalog()?), ["5"]);
    Ok(())
}

#[test]
fn an_answer_that_is_no_list_of_servers_or_libraries_does_not_look_empty() -> TestResult {
    let origin =
        plex(|_, path| (path == "/api/v2/resources").then(|| (200, json!({"resources": []}))))?;
    let connected = Client::new(Some(&origin))?.connect_with_token("account");
    assert!(matches!(connected, Err(Error::Invalid(_))));
    let session = server([("/library/sections", directory(json!("none")))])?;
    assert!(matches!(session.launch_catalog(), Err(Error::Invalid(_))));
    // Home's rows are one part of the app. It opens without them, and says so.
    let session = server([("/hubs", hub(json!("none")))])?;
    let catalog = session.launch_catalog()?;
    assert!(catalog.hubs.is_empty() && catalog.hubs_error.is_some());
    Ok(())
}

#[test]
fn a_long_list_with_odd_rows_repeats_and_skips_nothing() -> TestResult {
    // Two rows in three are good, in pages of fifty, whatever was asked for.
    const TOTAL: usize = 260;
    let good = |i: &usize| !i.is_multiple_of(3);
    let origin = {
        use std::io::{BufRead, BufReader, Write};
        // Only this server looks at where a page starts.
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        let uri = origin.clone();
        std::thread::spawn(move || {
            for mut stream in listener.incoming().map_while(std::result::Result::ok) {
                let uri = uri.clone();
                std::thread::spawn(move || -> std::io::Result<()> {
                    let mut lines = BufReader::new(stream.try_clone()?).lines();
                    let request = lines.next().transpose()?.unwrap_or_default();
                    while lines.next().transpose()?.is_some_and(|l| !l.is_empty()) {}
                    let target = request.split(' ').nth(1).unwrap_or_default();
                    let path = target.split('?').next().unwrap_or_default();
                    let start: usize = target
                        .split_once("Start=")
                        .and_then(|(_, rest)| rest.split('&').next()?.parse().ok())
                        .unwrap_or(0);
                    let row = |i: usize| match i % 6 {
                        0 => json!(null),
                        3 => json!({"ratingKey": i.to_string(), "title": []}),
                        _ => title(&i.to_string()),
                    };
                    let body = match path {
                        "/api/v2/user" => json!({"id": 1}),
                        "/api/v2/resources" => json!([{"name": "Den", "provides": "server",
                            "clientIdentifier": "den",
                            "connections": [{"uri": uri, "protocol": "http", "local": true}]}]),
                        "/library/sections" => directory(json!([named("1")])),
                        "/library/sections/1/all"
                        | "/library/metadata/9/allLeaves"
                        | "/library/sections/watchlist/all" => {
                            let rows: Vec<_> = (start..TOTAL).take(50).map(row).collect();
                            json!({"MediaContainer": {"offset": start, "size": rows.len(),
                                "totalSize": TOTAL, "Metadata": rows}})
                        }
                        _ => json!({"MediaContainer": {"machineIdentifier": "den"}}),
                    }
                    .to_string();
                    write!(
                        stream,
                        "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
                        body.len()
                    )
                });
            }
        });
        origin
    };
    let session = Client::new(Some(&origin))?.connect_with_token("account")?;
    let expected: Vec<_> = (0..TOTAL).filter(good).map(|i| i.to_string()).collect();

    let catalog = session.catalog()?;
    let shelf = &catalog.shelves[0].items;
    let shown: Vec<_> = shelf.iter().map(|item| item.key().to_owned()).collect();
    assert_eq!(shown, expected);
    assert_eq!(catalog.totals[0], TOTAL);
    assert_eq!(keys(session.songs("9")?), expected);
    let watchlist = session.watchlist()?.into_iter();
    let watchlist: Vec<_> = watchlist.map(|item| item.rating_key).collect();
    assert_eq!(watchlist, expected);

    // As a grid reads it.
    let mut grid = crate::state::Listing::default();
    let (query, mut start) = (LibraryQuery::new(1, None), 0);
    while !grid.is_settled() {
        let page = session.library_page("1", &query, start)?;
        start += page.sent;
        grid.extend(Ok(page));
    }
    assert_eq!((start, grid.total), (TOTAL, TOTAL));
    assert_eq!(keys(grid.items), expected);
    Ok(())
}

#[test]
fn somebody_without_a_name_stays_in_the_room() -> TestResult {
    for nameless in [
        json!({"id": 2}),
        json!({"id": 2, "title": null}),
        json!({"id": "2", "title": {"odd": 1}, "username": [], "thumb": 3}),
    ] {
        let users = json!([{"id": 1, "title": "me"}, nameless]);
        let room = json!({"id": "r", "title": "Film", "createdBy": 2, "users": users});
        let session = server([
            ("/rooms", json!({"rooms": [room.clone()]})),
            ("/rooms/r", room),
        ])?;
        let listed = session.rooms()?.pop().ok_or("it looked abandoned")?;
        for room in [listed, session.room("r")?] {
            let users: Vec<_> = room.users.iter().map(|u| (u.id, u.name())).collect();
            assert_eq!(users, [(1, "me"), (2, "Someone")]);
        }
    }
    Ok(())
}

#[test]
fn a_title_opens_and_plays_without_the_details_that_make_no_sense() -> TestResult {
    let page = json!({
        "ratingKey": "1", "type": "movie", "title": "Film", "rating": "great", "Genre": "Drama",
        "Rating": [4, {"value": []}],
        "Role": [{"tag": "Ana Reyes", "role": "Captain", "id": "x"}, {"role": "Nobody"}],
        "Marker": [{"type": "credits"},
            {"type": "intro", "startTimeOffset": 0, "endTimeOffset": 9}],
        "Media": [{"height": 1080, "width": "wide", "Part": [{"id": 5, "key": "/p.mkv", "Stream": [
            {"id": 7, "streamType": 2, "codec": "aac", "channels": [], "selected": "?",
                "title": {"odd": 1}},
            {"id": "x", "streamType": 3}, {"streamType": 3}, null,
            {"id": 8, "streamType": 3, "codec": 5, "forced": null}]}]}]
    });
    let session = server([("/library/metadata/1", metadata(among(&[page])))])?;
    let opened = session.item_page("1")?;
    assert!(opened.target.is_some());
    let cast: Vec<_> = opened.item.roles.iter().map(|r| r.tag.as_str()).collect();
    assert_eq!(cast, ["Ana Reyes"]);
    let details = session.playback_details("1")?;
    let tracks: Vec<_> = details.streams.iter().map(|s| s.id).collect();
    assert_eq!((tracks, details.markers.len()), (vec![7, 8], 1));
    assert_eq!(details.part_id, Some(5));

    let unnamed = json!({"ratingKey": "1", "type": "movie", "title": []});
    let session = server([("/library/metadata/1", metadata(json!([unnamed])))])?;
    assert!(session.item_page("1").is_err());
    Ok(())
}

#[test]
fn a_library_can_be_filtered_and_sorted_by_what_makes_sense() -> TestResult {
    let kind = |id: u8| json!({"key": format!("/all?type={id}"), "title": "Films", "active": 0});
    let mut odd = kind(2);
    odd["Filter"] = among(&[
        json!({"filter": "genre", "title": "Genre", "key": "/genres"}),
        json!({"filter": "year", "title": "Year", "key": 4.5}),
        json!({"filter": "studio", "title": "Studio", "key": null}),
    ]);
    odd["Sort"] = among(&[json!({"key": "added", "title": "Date", "defaultDirection": "up"})]);
    odd["active"] = json!(1);
    let types = among(&[kind(1), odd, kind(3)]);
    let body = json!({"MediaContainer": {"Meta": {"Type": types}}});
    let meta = server([("/library/sections/1/all", body)])?.library_meta("1")?;
    let numbers: Vec<_> = meta.grids().map(|(_, number)| number).collect();
    assert_eq!(numbers, [1, 2, 3]);
    let entry = meta.grid(2).ok_or("no second type")?;
    let filters: Vec<_> = entry.lists().map(|f| f.filter.as_str()).collect();
    assert_eq!(filters, ["genre", "year"]);
    let query = meta.default_query().ok_or("no query")?;
    assert_eq!(query.number(), 2);
    assert!(query.sorts_by(&entry.sorts[0]));
    Ok(())
}
