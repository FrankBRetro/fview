/* FVSHARE.REX - opens pictures, makes one palette for all of them (on a
   screen with a palette), maps each onto it, saves them as IMGs and the
   palette as SHARED.PAL in the first picture's folder.
     RX FVSHARE C:\PICS\A.PNG C:\PICS\B.GIF ...                        */
parse arg pics
if pics = '' then do; say 'RX FVSHARE picture [picture...]'; exit 5; end
options results
options failat 11
address 'FVIEW.1'
n = 0
do while pics ~= ''
    parse var pics pic pics
    'OPEN' pic
    if rc > 0 then do; say 'Cannot open' pic; iterate; end
    n = n + 1; win.n = result; file.n = pic
end
if n = 0 then exit 10
'SHARE ON'
if rc > 0 then do; say 'No shared palette on this screen (true colour?).'; exit 5; end
do i = 1 to n
    'WINDOW' win.i
    'REMAP'
    if rc > 0 then do; say 'Could not remap' file.i; iterate; end
    out = left(file.i, lastpos('.', file.i) - 1)'_P.IMG'
    'SAVE "'out'"'
    say file.i '->' out
end
folder = left(file.1, lastpos('\', file.1))
'SAVEPALETTE "'folder'SHARED.PAL"'
if rc = 0 then say 'Palette:' folder'SHARED.PAL'
