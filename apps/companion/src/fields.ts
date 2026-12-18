import { Schema as S } from "effect";

export const RoomId = S.String.check(S.isPattern(/^[A-Za-z0-9_-]{1,128}$/));
export const RatingKey = S.String.check(S.isPattern(/^[0-9]{1,20}$/));
export const Label = S.NonEmptyString.check(S.isMaxLength(160));
