// GoldenNote - A player script of our own, in the shape that hides its helpers.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For tests/unit/decipher_test.cpp. Nothing here comes from a real player: only the shape is
// the same. Words are cut from one string, a table holds the three operations, a dispatcher
// picks them by name, and the one call of it is where the signature is set. The value "n" is
// read too, but goes to something else.
var tape='join;;flip;n;swap;signature;get;chop;s;split;set'.split(";");
var Deck={swap:function(row,at){var kept=row[0];row[0]=row[at%row.length];row[at%row.length]=kept},
chop:function(row,count){row.splice(0,count)},
flip:function(row){row.reverse()}};
var Mixer=function(job,key,text){var row;if((job&6)===4){row=text[tape[9]](tape[1]);
Deck[tape[7]](row,key-410);
Deck[tape[4]](row,key-408);
Deck[tape[2]](row);
Deck[tape[4]](row,key-393);
Deck[tape[7]](row,key-412);
return row[tape[0]](tape[1])}
return text};
function load(address,machine){address[tape[10]](tape[5],Mixer(13,413,address[tape[6]](tape[8])));
machine.start(address.get("n"))}
