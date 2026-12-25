# A train's owners instead of helpers

The plan agreed on 2026-11-30, and how far it has come. The Russian copy
is `docs/ru/train-owners.md`.

## The idea

A train may have several owners. When two players' trains couple, the
bigger train belongs to both. Owners are equal: each sits in his own cab
and works its controls, nobody asks anybody. Instead of the helper's
ritual (ask, the engineer answers), a player will let his friends open
doors or work a cab's switches on his trains (stage 2).

One computer still runs a train's physics and DLLs: the server (a train
the server runs, `docs/car-architecture.md` step 5 part 6) or the openRTS
of one of its owners (its *host*). The other owners' hands go through the
server to where the train runs, as a helper's do. Owners and rights are
kept on the server for both kinds of trains; only where a hand goes
differs.

## Stages

1. **A train's owners** (built 2026-11-30). Besides its host, a train has
   other owners on the server (`Train::owners`), each with the car he sits
   in (its uid, the cab he was last in: `helper_input` watch).
   - Two players' trains coupled: the absorbed train's host hands his cars
     over (`openrts_handover`) and owns the train with its host, in his own
     cab; its other owners come along.
   - A train the server runs: the player given it is its owner. Taken into
     a player's train, or coupled to another the server runs: its owners
     own the result, each in the cab he sat in.
   - A cut: the part with an owner's cab goes to him; owners seated in it
     go with it. The host keeps the part with his cab (the car he drives
     from, else the only part with engines); a part with nobody's cab
     becomes STATIC, nobody's, once his openRTS sent its place and it
     stands (2026-12-12; until then it stayed his, as in RTS). Neither
     part known as his (no cab told, engines in both): both stay his.
   - A coupling of a player's locomotive with cars without an engine
     (another's train cut off and left): the locomotive's driver keeps his
     train and takes the cars in, whoever came up; the cars' other owners
     come along. Two trains with engines: the one that came up is taken in.
   - A train the server runs given to a player is a PLAYER train
     (2026-12-12: given again after it was taken away, it stayed STATIC).
   - An owner who leaves stays one: back (even in the menu), he is seated
     again in his cab once the host (or the server) runs the train. While
     the host is away the train stands; its owners are told once
     (`HelperState::owner_away`).
   - Out on foot and back aboard through a door (`ask`), an owner stays
     one, whatever its doors, in the car he came in by; coming aboard
     another train keeps his shares too (2026-12-02: he came back a guest
     and lost his engine at the cut). Only "Give my share of the train up"
     (`ask` with train 0) gives a share up.
   - Out of the cab on foot by its own train, still aboard on the server
     (an owner, helper or guest of it), Enter at a cab's door of that
     train takes him back in as into his own train's cab, with no `ask`
     (2026-12-12: an owner out of another's ЧМЭ3 was told "another player
     drives this train" and could not climb back in).
   - The dispatcher: `owner <train> <nick> [off]`, the server window's
     train menu "Other owners"; `trains`, `users` and the train list show
     them. The dispatcher's console in the game (2026-12-12): "Сделать
     совладельцем" beside "Отдать игроку" (which gives the train to that
     player alone: whoever had it loses it), and Track control's train
     menu "Добавить совладельца (игрока)".
2. **Guests and rights** (built 2026-11-30). Anyone may come aboard
   another's train: Enter at a door of any car (a cab or a vestibule) asks
   the server (`ask` with the car's uid as `seat`, `value` bit 1: its
   passenger doors stand open there). He comes in when its passenger doors
   stand open (a multiple unit at a platform) or one of its owners gave
   him "doors"; else he is refused ("its doors are shut"). Aboard he is a
   guest (`HelperState::guest`), on his feet at that door; with "controls"
   (`guest_controls`) his hands work its cabs, else the server drops them
   (`helper_input` other than watch). The rights: ticks "doors" and
   "controls" by each player in the players' list, kept on the player's
   computer (`mp_rights`) and sent to the server after each hello
   (`HelperKind::rights`, `nick`, `value` `rights_doors | rights_controls`);
   a guest aboard gets his new rights at once. "Leave the train" ends it;
   the train's host may let a guest go as a helper.
3. **No helper's ritual** (built with stage 1). An openRTS with
   `openrts_feature_owners` on a server with it never asks to be a helper:
   the players' list shows the owner's lines and "Give my share of the
   train up". An older openRTS on either side keeps the helpers; the
   `helper` command adds an owner for a newer one.
4. **The host leaves: another owner runs it** (not started), from the
   state kept on the server (`0x45FB`).
5. **The server runs the trains by default** (after rides; on in
   v0.74.0–v0.76.1, off by default again since 2026-12-23: the trains'
   DLLs on the server gave many bugs).

## The wire

- `openrts_feature_owners` (32) in both hellos (`openrts_player_features`;
  the menu's hello says it too).
- `helper` (`0x45F5`): `HelperState::owner` (5) at its controls, `user` /
  `nick` its host (0 «сервер»), trailing u32 `seat` (a car's uid, only when
  not 0); `owner_away` (6). To the host, `helper` `value` 2: an owner. An
  owner's `ask` with train 0 gives his share up. An owner's note comes after
  the coupling and the train's place, so his openRTS knows his seat's car.

Checked live on TestRoute_RTS: EngA backed into EngB's ЧС2, EngB owned it
in his cab; EngB's openRTS restarted, seated again from the menu; the
dispatcher added and removed EngC; a ВЛ80С the server ran, EngB at its
controls, taken into EngA's train: EngB in his ВЛ80С's cab.
